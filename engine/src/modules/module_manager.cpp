#include "conjure/modules/module_manager.h"

#include "conjure/modules/module_error.h"
#include "conjure/modules/module_events.h"
#include "conjure/modules/module_resolver.h"
#include "modules/log_category.h"
#include "modules/module_loader.h"
#include "modules/module_record.h"
#include "modules/path_text.h"
#include "modules/shadow_copy.h"

#include "conjure/core/assert.h"
#include "conjure/core/error.h"
#include "conjure/core/jobs/main_thread.h"
#include "conjure/core/log.h"
#include "conjure/core/native_path.h"
#include "conjure/core/string_id.h"
#include "conjure/core/string_utils.h"
#include "conjure/core/vfs/native_file_system.h"

#include <algorithm>
#include <array>
#include <filesystem>
#include <format>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <type_traits>
#include <utility>
#include <vector>

using namespace conjure;
using namespace conjure::core;
using namespace conjure::modules;
using conjure::modules::detail::path_text;

namespace {
    error sync_point_error(const char *operation) {
        return make_error(
          error_code::INVALID_STATE,
          "module_manager::{} must run on the main thread outside a frame",
          operation
        );
    }

    std::string join_names(const module_registry &registry, std::span<const module_id> ids) {
        std::string text = {};
        for (const module_id id : ids) {
            if (!text.empty()) {
                text.append(", ");
            }
            text.append(registry.is_valid(id) ? registry.manifest(id).name : to_string(id));
        }
        return text;
    }

    // True when both name one file or folder, however they spell it. Both are absolute or empty; an empty one, the
    // root of a static module, is no folder.
    bool is_same_path(const std::filesystem::path &left, const std::filesystem::path &right) {
        if (left.empty() || right.empty()) {
            return false;
        }
        std::error_code missing = {};
        return left.lexically_normal() == right.lexically_normal()
          || std::filesystem::equivalent(
            core::native_path(left),
            core::native_path(right),
            missing
          );
    }

    /*-----------------------------------------------------------------------*/
    // export_layout: the binary folder

    // Link and debug by-products that ConjureModule.cmake writes next to a module's binary: import
    // and static libraries, export files, incremental-link state and native symbols (.pdb files and
    // .dSYM bundles). A shipped game loads none of them. Lower case: matched ignoring ASCII case.
    constexpr std::array<std::string_view, 6> EXPORT_SKIPPED_EXTENSIONS = {
        ".lib", ".exp", ".ilk", ".a", ".pdb", ".dsym",
    };

    // The native spelling is compared, so no conversion of the name can fail. The comparison ignores
    // ASCII case on every platform (module_alpha.PDB stays out on Linux too); a character outside
    // ASCII never matches.
    bool extension_matches(const std::filesystem::path::string_type &extension, std::string_view expected) noexcept {
        using code_unit = std::make_unsigned_t<std::filesystem::path::value_type>;
        if (extension.size() != expected.size()) {
            return false;
        }
        for (usize index = 0; index < expected.size(); ++index) {
            const code_unit unit = static_cast<code_unit>(extension[index]);
            if (unit > 0x7F) {
                return false;
            }
            if (str::to_lower(static_cast<char>(unit)) != expected[index]) {
                return false;
            }
        }
        return true;
    }

    // Matched by name whatever the entry is: a .dSYM is a bundle folder, the others are files.
    bool is_export_by_product(const std::filesystem::path &entry) {
        const std::filesystem::path extension = entry.extension();
        for (const std::string_view skipped : EXPORT_SKIPPED_EXTENSIONS) {
            if (extension_matches(extension.native(), skipped)) {
                return true;
            }
        }
        return false;
    }

    result<void> copy_binary_folder(
      std::string_view moduleName,
      const std::filesystem::path &source,
      const std::filesystem::path &target,
      std::vector<std::filesystem::path> &openFolders,
      const std::function<bool(u64, u64)> &progress
    );

    // Copies the entries of 'source' into the existing folder 'target', leaving out the by-products.
    // Links are followed: a linked file ships as a file, a linked folder as a folder, since the shipped
    // game cannot rely on a link target outside its own tree. Existing files in 'target' are
    // overwritten; files of an earlier export that are not in 'source' stay. The folder is listed in
    // the long form (native_path.h); each entry is named and passed on below 'source' as it was given.
    result<void> copy_binary_entries(
      std::string_view moduleName,
      const std::filesystem::path &source,
      const std::filesystem::path &target,
      std::vector<std::filesystem::path> &openFolders,
      const std::function<bool(u64, u64)> &progress
    ) {
        std::error_code failure = {};
        std::filesystem::directory_iterator iterator(core::native_walk_root(source), failure);
        const std::filesystem::directory_iterator end = {};
        for (; !failure && iterator != end; iterator.increment(failure)) {
            const std::filesystem::directory_entry &entry = *iterator;
            if (is_export_by_product(entry.path())) {
                continue;
            }

            const std::filesystem::path entryPath = source / entry.path().filename();
            const std::filesystem::path destination = target / entry.path().filename();
            std::error_code statusFailure = {};
            const std::filesystem::file_status status = entry.status(statusFailure);
            if (std::filesystem::is_directory(status)) {
                CONJURE_TRY(copy_binary_folder(moduleName, entryPath, destination, openFolders, progress));
                continue;
            }
            if (!std::filesystem::is_regular_file(status)) {
                // A broken link, a device, a pipe or a socket: the game could not use it, and skipping
                // it silently would hide a broken build output.
                return core::make_error(
                  module_error::EXPORT_FAILED,
                  "module '{}': cannot copy '{}': {}",
                  moduleName,
                  path_text(entryPath),
                  statusFailure
                    ? core::system_error_message(statusFailure)
                    : std::string("it is neither a file nor a folder")
                );
            }

            const auto copied = vfs::copy_native_file_in_pieces(entryPath, destination, progress);
            if (!copied) {
                if (copied.get_error().is(error_code::CANCELLED)) {
                    return copied.get_error();
                }
                return core::make_error(
                  module_error::EXPORT_FAILED,
                  "module '{}': cannot copy '{}' to '{}': {}",
                  moduleName,
                  path_text(entryPath),
                  path_text(destination),
                  copied.get_error().message()
                );
            }
        }
        if (failure) {
            // A listing that fails halfway must not pass for a complete copy.
            return core::make_error(
              module_error::EXPORT_FAILED,
              "module '{}': cannot list '{}': {}",
              moduleName,
              path_text(source),
              core::system_error_message(failure)
            );
        }
        return {};
    }

    // 'openFolders' holds the canonical paths of the folders being copied, so a link back to one of
    // them is EXPORT_FAILED instead of a copy that recurses until the path is too long.
    result<void> copy_binary_folder(
      std::string_view moduleName,
      const std::filesystem::path &source,
      const std::filesystem::path &target,
      std::vector<std::filesystem::path> &openFolders,
      const std::function<bool(u64, u64)> &progress
    ) {
        // canonical() returns the classic form whatever form it is given (the standard library drops the
        // extended-length prefix on Windows), so every entry of 'openFolders' compares in the same form.
        std::error_code failure = {};
        const std::filesystem::path canonicalSource =
          std::filesystem::canonical(core::native_path(source), failure);
        if (failure) {
            return core::make_error(
              module_error::EXPORT_FAILED,
              "module '{}': cannot resolve '{}': {}",
              moduleName,
              path_text(source),
              core::system_error_message(failure)
            );
        }
        if (std::find(openFolders.begin(), openFolders.end(), canonicalSource) != openFolders.end()) {
            return core::make_error(
              module_error::EXPORT_FAILED,
              "module '{}': '{}' links back to '{}', a folder that contains it",
              moduleName,
              path_text(source),
              path_text(canonicalSource)
            );
        }
        std::filesystem::create_directories(core::native_path(target), failure);
        if (failure) {
            return core::make_error(
              module_error::EXPORT_FAILED,
              "module '{}': cannot create '{}': {}",
              moduleName,
              path_text(target),
              core::system_error_message(failure)
            );
        }

        openFolders.push_back(canonicalSource);
        const result<void> copied = copy_binary_entries(moduleName, source, target, openFolders, progress);
        openFolders.pop_back();
        return copied;
    }

    // Removes every by-product under 'folder', at any depth, without following links: a linked entry is
    // removed as a link and a linked folder is not entered.
    result<void> remove_by_products(std::string_view moduleName, const std::filesystem::path &folder) {
        // Collected first and removed after the listing, so no entry disappears under the iterator. The
        // folder is listed in the long form (native_path.h); the entries are kept below 'folder' as given.
        std::vector<std::filesystem::path> byProducts = {};
        std::vector<std::filesystem::path> subfolders = {};
        std::error_code failure = {};
        std::filesystem::directory_iterator iterator(core::native_walk_root(folder), failure);
        const std::filesystem::directory_iterator end = {};
        for (; !failure && iterator != end; iterator.increment(failure)) {
            const std::filesystem::directory_entry &entry = *iterator;
            const std::filesystem::path entryPath = folder / entry.path().filename();
            if (is_export_by_product(entry.path())) {
                byProducts.push_back(entryPath);
                continue;
            }
            std::error_code statusFailure = {};
            if (std::filesystem::is_directory(entry.symlink_status(statusFailure))) {
                subfolders.push_back(entryPath);
            }
        }
        if (failure) {
            return core::make_error(
              module_error::EXPORT_FAILED,
              "module '{}': cannot list '{}': {}",
              moduleName,
              path_text(folder),
              core::system_error_message(failure)
            );
        }

        for (const std::filesystem::path &byProduct : byProducts) {
            std::filesystem::remove_all(core::native_walk_root(byProduct), failure);
            if (failure) {
                return core::make_error(
                  module_error::EXPORT_FAILED,
                  "module '{}': cannot remove '{}' left by an earlier export: {}",
                  moduleName,
                  path_text(byProduct),
                  core::system_error_message(failure)
                );
            }
        }
        for (const std::filesystem::path &subfolder : subfolders) {
            CONJURE_TRY(remove_by_products(moduleName, subfolder));
        }
        return {};
    }

    // An earlier export into the same output folder, made before the by-products were left out, put
    // them in 'target'; they would still ship. Nothing is removed when 'target' is 'source' or holds it
    // (an output folder overlapping the module root), so a module's own symbols are never lost.
    result<void> remove_stale_by_products(
      std::string_view moduleName,
      const std::filesystem::path &source,
      const std::filesystem::path &target
    ) {
        std::error_code failure = {};
        if (!std::filesystem::is_directory(core::native_path(target), failure)) {
            return {};      // a first export; a file in the way is reported when the folder is created
        }
        // Both canonical paths come back in the classic form (see copy_binary_folder), so they compare.
        const std::filesystem::path canonicalSource =
          std::filesystem::canonical(core::native_path(source), failure);
        if (failure) {
            return core::make_error(
              module_error::EXPORT_FAILED,
              "module '{}': cannot resolve '{}': {}",
              moduleName,
              path_text(source),
              core::system_error_message(failure)
            );
        }
        const std::filesystem::path canonicalTarget =
          std::filesystem::canonical(core::native_path(target), failure);
        if (failure) {
            return core::make_error(
              module_error::EXPORT_FAILED,
              "module '{}': cannot resolve '{}': {}",
              moduleName,
              path_text(target),
              core::system_error_message(failure)
            );
        }
        // Compared element by element: target holds source when all of target's elements start source's.
        const bool targetHoldsSource = std::mismatch(
          canonicalTarget.begin(), canonicalTarget.end(), canonicalSource.begin(), canonicalSource.end()
        ).first == canonicalTarget.end();
        if (targetHoldsSource) {
            return {};
        }
        return remove_by_products(moduleName, target);
    }

    // The folder a native load of 'record' copies its binary into: the manager's instance folder, made below the
    // root at its first use. Empty (open in place) only without shadow copies. Otherwise open_module_binary's own
    // checks (check_module_binary) run first, so a host without shared libraries or a missing binary fails here
    // as open_module_binary would report it and makes no instance folder; an empty path never stands for a missing
    // binary, which could appear before open_module_binary looks and then be loaded in place.
    result<std::filesystem::path> shadow_directory_for(
      const module_manager_desc &desc,
      std::unique_ptr<modules::detail::shadow_cache_instance> &instance,
      const module_record &record
    ) {
        if (!desc.shadowCopyBinaries) {
            return std::filesystem::path();
        }
        CONJURE_TRY(modules::detail::check_module_binary(record.manifest, record.binaryPath, desc));
        if (instance != nullptr) {
            return instance->directory();
        }

        result<std::unique_ptr<modules::detail::shadow_cache_instance>> created =
          modules::detail::shadow_cache_instance::create(desc.shadowCopyDirectory);
        if (!created.has_value()) {
            return core::make_error(
              module_error::BINARY_COPY_FAILED,
              "module '{}': cannot shadow copy '{}': {}",
              record.manifest.name,
              path_text(record.binaryPath),
              created.get_error().message()
            );
        }
        instance = std::move(created).value();
        return instance->directory();
    }

    /// <summary>
    /// True for a module export_layout writes: not linked into the program, not an engine module and not editor-only.
    /// </summary>
    [[nodiscard]] bool is_exported(const module_record &record) noexcept {
        return record.staticDesc == nullptr && record.manifest.kind != module_kind::ENGINE
          && !record.manifest.editorOnly;
    }

    /// <summary>
    /// Starts a load with no module named as loading and no refusal, and puts back what the manager held when the
    /// load ends: a module may load another one from its entry or onActivated, and the outer load is still under
    /// way after the inner one.
    /// </summary>
    class nested_load_scope {
        private:
            module_id &mLoading;                // no default: the manager's members, bound by the constructor
            std::string &mRefusal;
            module_id mOuterLoading = {};
            std::string mOuterRefusal = {};

        public:
            nested_load_scope(module_id &loading, std::string &refusal) :
                mLoading(loading),
                mRefusal(refusal),
                mOuterLoading(std::exchange(loading, {})),
                mOuterRefusal(std::exchange(refusal, {})) {}

            ~nested_load_scope() {
                mLoading = mOuterLoading;
                mRefusal = std::move(mOuterRefusal);
            }

            nested_load_scope(const nested_load_scope &) = delete;
            nested_load_scope &operator=(const nested_load_scope &) = delete;
    };
}

/*===========================================================================*/
/*===========================================================================*/
// Constructors and destructors

module_manager::module_manager(const module_manager_desc &desc, event_bus &events) :
    mDesc(desc),
    mEvents(&events) {
    // Removes what managers that have gone left in the shared root; this manager's own folder is made lazily,
    // at its first shadow copy (shadow_directory_for), so a host that never loads a native binary makes none.
    if (mDesc.shadowCopyBinaries) {
        modules::detail::clean_shadow_copy_cache(mDesc.shadowCopyDirectory);
    }
}

module_manager::~module_manager() {
    unload_all();

    // A FAULTED module's binary may still be referenced after the manager goes: a consumer kept live uses of it
    // (an asset type whose loader and payloads outlive the manager, say), and the subsystems that hold them stop
    // later. Its handle is given up instead of closed, so the binary stays mapped until the process exits (code
    // sweep A14-2). On Windows its shadow copy then stays in the instance folder for a later start to remove.
    for (const module_id id : mRegistry.all()) {
        module_record *record = mRegistry.record(id);
        if (record == nullptr || record->state != module_state::FAULTED || !record->library.is_loaded()) {
            continue;
        }
        CONJURE_LOG_WARN(
          LOG_MODULES,
          "module '{}' is FAULTED; its binary '{}' stays mapped until the process exits",
          record->manifest.name,
          path_text(record->library.path())
        );
        record->library.leak();
    }
}


/*===========================================================================*/
/*===========================================================================*/
// Host setup

void module_manager::add_consumer(module_consumer &consumer) {
    CONJURE_ASSERT(!any_loaded(), "add_consumer while a module is loaded");
    const bool present = std::find(mConsumers.begin(), mConsumers.end(), &consumer) != mConsumers.end();
    CONJURE_ASSERT(!present, "add_consumer: consumer '{}' was already added", consumer.name());
    if (any_loaded() || present) {
        return;
    }
    mConsumers.push_back(&consumer);
}

void module_manager::remove_consumer(module_consumer &consumer) {
    CONJURE_ASSERT(!any_loaded(), "remove_consumer while a module is loaded");
    if (any_loaded()) {
        return;
    }
    mConsumers.erase(std::remove(mConsumers.begin(), mConsumers.end(), &consumer), mConsumers.end());
}

result<void> module_manager::add_late_consumer(module_consumer &consumer) {
    if (!check_sync_point("add_late_consumer")) {
        return sync_point_error("add_late_consumer");
    }
    const bool present = std::find(mConsumers.begin(), mConsumers.end(), &consumer) != mConsumers.end();
    CONJURE_ASSERT(!present, "add_late_consumer: consumer '{}' was already added", consumer.name());
    if (present) {
        return core::make_error(
          error_code::INVALID_ARGUMENT,
          "add_late_consumer: consumer '{}' was already added",
          consumer.name()
        );
    }
    mConsumers.push_back(&consumer);

    result<void> first = {};
    // A copy: nothing here changes the load order, but a consumer's attach() is free to read it.
    const std::vector<module_id> loaded(mRegistry.load_order().begin(), mRegistry.load_order().end());
    for (const module_id id : loaded) {
        module_record *record = mRegistry.record(id);
        if (record == nullptr || record->state != module_state::LOADED || record->context == nullptr) {
            continue;
        }
        const result<void> validated = consumer.validate(id, record->registrations, mRegistry);
        if (validated.has_value()) {
            consumer.attach(id, *record->context, record->registrations);
            continue;
        }
        error refusal = core::make_error(
          module_error::REGISTRATION_CONFLICT,
          "consumer '{}' refused loaded module '{}': {}; the module stays loaded without it",
          consumer.name(),
          record->manifest.name,
          validated.get_error().message()
        );
        CONJURE_LOG_ERROR(LOG_MODULES, "{}", refusal.message());
        if (first.has_value()) {
            first = std::move(refusal);
        }
    }
    return first;
}


/*===========================================================================*/
/*===========================================================================*/
// Registration

result<module_id> module_manager::add_static_module(const static_module_desc &desc) {
    const std::string source = std::format("<static:{}>", desc.identifier == nullptr ? "" : desc.identifier);
    const std::string_view manifestText = desc.manifestJson == nullptr ? std::string_view() : desc.manifestJson;
    CONJURE_TRY_ASSIGN(module_manifest manifest, parse_module_manifest(manifestText, source));
    return register_manifest(std::move(manifest), {}, &desc);
}

result<module_id> module_manager::add_manifest(const std::filesystem::path &manifestPath) {
    std::error_code ignored = {};
    const std::filesystem::path path = std::filesystem::absolute(manifestPath, ignored);
    result<module_manifest> manifest = load_module_manifest(manifestPath);
    result<module_id> added = manifest.has_value()
      ? register_manifest(std::move(manifest.value()), path.parent_path(), nullptr)
      : result<module_id>(manifest.get_error());
    remember_rejection(path, added);
    return added;
}

result<discover_report> module_manager::discover(const std::filesystem::path &searchDirectory) {
    std::error_code failure = {};
    if (!std::filesystem::is_directory(core::native_path(searchDirectory), failure)) {
        return core::make_error(
          module_error::MANIFEST_NOT_FOUND,
          "module search directory '{}' does not exist",
          path_text(searchDirectory)
        );
    }

    // The non-throwing increment: engine code never throws, and a listing that fails halfway
    // reports the same error as one that cannot start. The directory is listed in the long form
    // (native_path.h); the manifests are registered below 'searchDirectory' as it was given, so the
    // module roots and binary paths the registry reports keep that form.
    std::vector<std::filesystem::path> manifests = {};
    std::filesystem::directory_iterator iterator(core::native_walk_root(searchDirectory), failure);
    for (const std::filesystem::directory_iterator end = {}; !failure && iterator != end; iterator.increment(failure)) {
        const std::filesystem::directory_entry &entry = *iterator;
        std::error_code ignored = {};
        if (!entry.is_directory(ignored)) {
            continue;
        }
        const std::filesystem::path manifest = searchDirectory / entry.path().filename() / MODULE_MANIFEST_FILE_NAME;
        if (std::filesystem::is_regular_file(core::native_path(manifest), ignored)) {
            manifests.push_back(manifest);
        }
    }
    if (failure) {
        // An unreadable directory must not pass for an empty one: the project would silently
        // start without its plugins.
        return core::make_error(
          module_error::MANIFEST_NOT_FOUND,
          "cannot list module search directory '{}': {}",
          path_text(searchDirectory),
          core::system_error_message(failure)
        );
    }
    const auto byDirectoryName = [](const std::filesystem::path &left, const std::filesystem::path &right) {
        return path_text(left.parent_path().filename()) < path_text(right.parent_path().filename());
    };
    std::sort(manifests.begin(), manifests.end(), byDirectoryName);

    discover_report report = {};
    for (const std::filesystem::path &manifest : manifests) {
        const result<module_id> registered = add_manifest(manifest);
        if (registered.has_value()) {
            ++report.added;
        } else {
            report.rejected.push_back({manifest, registered.get_error()});
        }
    }
    CONJURE_LOG_INFO(
      LOG_MODULES,
      "discovered {} module(s) in '{}' ({} rejected)",
      report.added,
      path_text(searchDirectory),
      report.rejected.size()
    );
    return report;
}


/*===========================================================================*/
/*===========================================================================*/
// Synchronous operations

result<void> module_manager::load_all() {
    if (!check_sync_point("load_all")) {
        return sync_point_error("load_all");
    }

    std::vector<module_id> candidates = {};
    for (const module_id id : mRegistry.all()) {
        const module_record &record = *mRegistry.record(id);
        if (record.is_loadable()) {
            candidates.push_back(id);
        }
    }

    resolution_input input = {};
    input.candidates = candidates;
    input.loaded = mRegistry.load_order();
    input.registry = &mRegistry;
    input.engineVersion = mDesc.engineVersion;
    input.engineFeatures = mDesc.engineFeatures;
    resolution_result resolved = resolve_load_order(input);

    result<void> first = {};
    for (resolution_failure &failure : resolved.failures) {
        if (first.has_value()) {
            first = failure.error;
        }
        fail_record(*mRegistry.record(failure.id), std::move(failure.error));
    }

    const result<void> loaded = load_resolved(resolved.order, false);
    if (first.has_value() && !loaded.has_value()) {
        first = loaded.get_error();
    }
    return first;
}

result<void> module_manager::load(module_id id) {
    if (!check_sync_point("load")) {
        return sync_point_error("load");
    }
    CONJURE_TRY_ASSIGN(module_record *record, checked_record(id));
    if (record->state == module_state::LOADED) {
        return core::make_error(module_error::ALREADY_LOADED, "module '{}' is already loaded", record->manifest.name);
    }
    if (record->state == module_state::SKIPPED) {
        return core::make_error(
          module_error::PLATFORM_UNSUPPORTED,
          "module '{}' does not support this platform ({})",
          record->manifest.name,
          to_string(record->manifest.platforms)
        );
    }

    // The transitive closure of unloaded dependencies, each at most once.
    std::vector<module_id> candidates = {};
    std::vector<module_id> pending = {id};
    while (!pending.empty()) {
        const module_id current = pending.back();
        pending.pop_back();
        if (std::find(candidates.begin(), candidates.end(), current) != candidates.end()) {
            continue;
        }
        candidates.push_back(current);
        for (const module_dependency &dependency : mRegistry.manifest(current).dependencies) {
            const module_id dependencyId = mRegistry.find(string_id(dependency.name));
            const module_record *dependencyRecord = mRegistry.record(dependencyId);
            if (dependencyRecord != nullptr && dependencyRecord->is_loadable()) {
                pending.push_back(dependencyId);
            }
        }
    }

    resolution_input input = {};
    input.candidates = candidates;
    input.loaded = mRegistry.load_order();
    input.registry = &mRegistry;
    input.engineVersion = mDesc.engineVersion;
    input.engineFeatures = mDesc.engineFeatures;
    resolution_result resolved = resolve_load_order(input);

    result<void> requested = {};
    for (resolution_failure &failure : resolved.failures) {
        if (failure.id == id) {
            requested = failure.error;
        }
        fail_record(*mRegistry.record(failure.id), std::move(failure.error));
    }
    if (!requested.has_value()) {
        return requested;
    }
    return load_resolved(resolved.order, true);
}

result<void> module_manager::unload(module_id id, unload_policy policy) {
    if (!check_sync_point("unload")) {
        return sync_point_error("unload");
    }
    CONJURE_TRY_ASSIGN(module_record *record, checked_record(id));
    if (record->state != module_state::LOADED) {
        return core::make_error(
          module_error::NOT_LOADED,
          "module '{}' is {}, not LOADED",
          record->manifest.name,
          record->state
        );
    }
    CONJURE_TRY(precheck_unload(*record, policy));
    return unload_checked(*record);
}

result<void> module_manager::unload(module_id id) {
    return unload(id, mDesc.defaultUnloadPolicy);
}

result<void> module_manager::reload(module_id id, reload_scope scope) {
    if (!check_sync_point("reload")) {
        return sync_point_error("reload");
    }
    CONJURE_TRY_ASSIGN(module_record *record, checked_record(id));
    if (record->state != module_state::LOADED) {
        return core::make_error(
          module_error::NOT_LOADED,
          "module '{}' is {}, not LOADED",
          record->manifest.name,
          record->state
        );
    }

    std::vector<module_id> cascade = {};
    collect_reload_cascade(*record, cascade);

    // Pre-checks are side-effect free: a veto anywhere in the cascade reloads nothing. Instances
    // are snapshotted and restored, so a consumer that can snapshot them does not count them as "in
    // use" here. One that cannot still vetoes: the assets consumer refuses while an asset of one of
    // the module's types is loaded or in flight, since the type could not be unregistered (code sweep
    // A14-2).
    for (const module_id member : cascade) {
        for (module_consumer *consumer : mConsumers) {
            if (scope == reload_scope::MANAGED_ONLY && !consumer->participates_in_managed_reload()) {
                continue;
            }
            CONJURE_TRY(consumer->can_detach(member, unload_policy::REMOVE_INSTANCES));
        }
    }

    CONJURE_LOG_INFO(
      LOG_MODULES,
      "reloading module '{}' ({}, cascade: {})",
      record->manifest.name,
      to_string(scope),
      join_names(mRegistry, cascade)
    );
    if (scope == reload_scope::MANAGED_ONLY) {
        return reload_managed(cascade);
    }
    return reload_full(cascade);
}

void module_manager::unload_all() {
    if (!check_sync_point("unload_all")) {
        return;
    }
    while (!mRegistry.load_order().empty()) {
        const module_id id = mRegistry.load_order().back();
        module_record &record = *mRegistry.record(id);
        const result<void> unloaded = unload_checked(record);
        if (!unloaded.has_value()) {
            // unload_checked already took the record out of the load order (FAULTED), so the loop
            // makes progress; the error is kept in last_error().
            CONJURE_LOG_ERROR(LOG_MODULES, "unload_all: {}", unloaded.get_error().message());
        }
    }
}


/*===========================================================================*/
/*===========================================================================*/
// Deferred operations

void module_manager::request_load(module_id id) {
    pending_operation operation = {};
    operation.kind = pending_kind::LOAD;
    operation.id = id;
    enqueue(operation);
}

void module_manager::request_unload(module_id id, unload_policy policy) {
    pending_operation operation = {};
    operation.kind = pending_kind::UNLOAD;
    operation.id = id;
    operation.policy = policy;
    enqueue(operation);
}

void module_manager::request_reload(module_id id, reload_scope scope) {
    pending_operation operation = {};
    operation.kind = pending_kind::RELOAD;
    operation.id = id;
    operation.scope = scope;
    enqueue(operation);
}

void module_manager::apply_pending() {
    if (!mHasPending.load(std::memory_order_relaxed)) {
        return;
    }
    if (!check_sync_point("apply_pending")) {
        return;
    }

    // Requests enqueued by handlers while applying wait for the next frame.
    std::vector<pending_operation> operations = std::move(mPending);
    mPending = {};
    mHasPending.store(false, std::memory_order_relaxed);
    for (const pending_operation &operation : operations) {
        apply_one(operation);
    }
}

usize module_manager::pending_count() const noexcept {
    return mPending.size();
}


/*===========================================================================*/
/*===========================================================================*/
// Views

const module_registry &module_manager::registry() const noexcept {
    return mRegistry;
}

module_registry &module_manager::registry() noexcept {
    return mRegistry;
}

std::span<const discover_rejection> module_manager::rejected_manifests() const noexcept {
    return mRejections;
}

const service_table &module_manager::services() const noexcept {
    return mServices;
}

const module_manager_desc &module_manager::desc() const noexcept {
    return mDesc;
}

bool module_manager::any_loaded() const noexcept {
    return !mRegistry.load_order().empty();
}

module_id module_manager::loading() const noexcept {
    return mLoading;
}

void module_manager::refuse_loading(std::string_view reason) {
    const bool running = mRegistry.is_valid(mLoading);
    CONJURE_ASSERT(running, "refuse_loading: no module is loading");
    if (!running) {
        return;
    }
    // load_one reads it when the module's code returns: after the entry, and after onActivated.
    if (!mLoadRefusal.empty()) {
        mLoadRefusal.append("; ");
    }
    mLoadRefusal.append(reason);
}

bool module_manager::binary_contains(module_id id, const void *address) const noexcept {
    const module_record *record = mRegistry.record(id);
    return record != nullptr && record->library.contains(address);
}

result<void> module_manager::check_export() const {
    for (const module_id id : mRegistry.load_order()) {
        const module_record &record = *mRegistry.record(id);
        if (!is_exported(record)) {
            continue;
        }
        for (const module_dependency &dependency : record.manifest.dependencies) {
            const module_id target = mRegistry.find(string_id(dependency.name));
            if (!dependency.optional && target.is_valid() && mRegistry.manifest(target).editorOnly) {
                return core::make_error(
                  module_error::EXPORT_FAILED,
                  "module '{}' requires '{}', which is editor-only and stays out of the game; make the dependency "
                  "optional, or '{}' editor-only too",
                  record.manifest.name,
                  dependency.name,
                  record.manifest.name
                );
            }
        }
    }
    return {};
}

result<void> module_manager::export_layout(
  const std::filesystem::path &outputDirectory,
  build_config targetConfig
) const {
    CONJURE_TRY_ASSIGN(const auto layout, capture_export_layout());
    return layout.write(outputDirectory, targetConfig);
}

result<module_export_layout> module_manager::capture_export_layout() const {
    CONJURE_TRY(check_export());
    module_export_layout layout = {};
    for (const module_id id : mRegistry.load_order()) {
        const module_record &record = *mRegistry.record(id);
        if (is_exported(record)) {
            auto &item = layout.mSources.emplace_back();
            item.rootDirectory = record.rootDirectory;
            item.manifest = record.manifest;
            item.manifest.managedAssemblies = record.registrations.managedAssemblies;
            item.manifest.contentDirectories.clear();
        }
    }
    return layout;
}

result<void> module_export_layout::write(
  const std::filesystem::path &outputDirectory,
  build_config targetConfig,
  const std::function<bool(u64, u64)> &progress
) const {
    const binary_triplet triplet = host_binary_triplet(targetConfig);
    for (const auto &record : mSources) {
        const auto &manifest = record.manifest;
        if (progress && !progress(0, 0)) {
            return make_error(error_code::CANCELLED, "stopped copying modules");
        }
        const std::filesystem::path targetRoot = outputDirectory / "modules" / manifest.name;
        std::error_code failure = {};
        // The manifest written below lists less than the module's own, which it would replace.
        const bool isOwnFolder = std::filesystem::equivalent(
          core::native_path(targetRoot),
          core::native_path(record.rootDirectory),
          failure
        );
        if (isOwnFolder) {
            return core::make_error(
              module_error::EXPORT_FAILED,
              "module '{}': the export would write over the module's own folder '{}'",
              manifest.name,
              path_text(targetRoot)
            );
        }
        std::filesystem::create_directories(core::native_path(targetRoot), failure);
        if (failure) {
            return core::make_error(
              module_error::EXPORT_FAILED,
              "module '{}': cannot create '{}': {}",
              manifest.name,
              path_text(targetRoot),
              core::system_error_message(failure)
            );
        }

        // Registered assemblies ship with the manifest. Content travels in the game's pack.
        const json::document exported = write_module_manifest(manifest, false);
        const result<void> written = exported.write_file(targetRoot / MODULE_MANIFEST_FILE_NAME, true);
        if (!written.has_value()) {
            return core::make_error(
              module_error::EXPORT_FAILED,
              "module '{}': cannot write its manifest: {}",
              manifest.name,
              written.get_error().message()
            );
        }

        if (!manifest.binary.empty()) {
            const std::filesystem::path sourceBin = module_binary_directory(record.rootDirectory, triplet);
            if (!std::filesystem::is_directory(core::native_path(sourceBin), failure)) {
                return core::make_error(
                  module_error::BINARY_NOT_FOUND,
                  "module '{}': no {} binaries at '{}'; build the project in {} first",
                  manifest.name,
                  to_string(triplet),
                  path_text(sourceBin),
                  to_string(targetConfig)
                );
            }
            // Entry by entry rather than one recursive copy: the link and debug by-products of the
            // module build (EXPORT_SKIPPED_EXTENSIONS) stay behind, everything else ships.
            const std::filesystem::path targetBin = module_binary_directory(targetRoot, triplet);
            CONJURE_TRY(remove_stale_by_products(manifest.name, sourceBin, targetBin));
            std::vector<std::filesystem::path> openFolders = {};
            CONJURE_TRY(copy_binary_folder(manifest.name, sourceBin, targetBin, openFolders, progress));
        }

        // The registration set holds the manifest's assemblies plus those the entry added through
        // module_registrar::register_managed_assembly(); the exported game needs every one of them.
        for (const std::string &assembly : manifest.managedAssemblies) {
            const std::filesystem::path source = record.rootDirectory / assembly;
            const std::filesystem::path target = targetRoot / assembly;
            if (!std::filesystem::is_regular_file(core::native_path(source), failure)) {
                return core::make_error(
                  module_error::EXPORT_FAILED,
                  "module '{}': managed assembly '{}' does not exist",
                  manifest.name,
                  path_text(source)
                );
            }
            std::filesystem::create_directories(core::native_path(target.parent_path()), failure);
            if (failure) {
                return core::make_error(
                  module_error::EXPORT_FAILED,
                  "module '{}': cannot create '{}': {}",
                  manifest.name,
                  path_text(target.parent_path()),
                  core::system_error_message(failure)
                );
            }
            const auto copied = vfs::copy_native_file_in_pieces(source, target, progress);
            if (!copied) {
                if (copied.get_error().is(error_code::CANCELLED)) {
                    return copied.get_error();
                }
                return core::make_error(
                  module_error::EXPORT_FAILED,
                  "module '{}': cannot copy '{}' to '{}': {}",
                  manifest.name,
                  path_text(source),
                  path_text(target),
                  copied.get_error().message()
                );
            }
        }
        CONJURE_LOG_INFO(LOG_MODULES, "exported module '{}' to '{}'", manifest.name, path_text(targetRoot));
    }
    return {};
}


/*===========================================================================*/
/*===========================================================================*/
// Private methods: checks and registration

bool module_manager::check_sync_point(const char *operation) const {
    const bool mainThread = jobs::is_main_thread();
    CONJURE_ASSERT(mainThread, "module_manager::{} must run on the main thread", operation);
    const bool insideFrame = mDesc.isInsideFrame != nullptr && mDesc.isInsideFrame(mDesc.insideFrameUser);
    CONJURE_ASSERT(!insideFrame, "module_manager::{} must run outside a frame", operation);
    return mainThread && !insideFrame;
}

result<module_record *> module_manager::checked_record(module_id id) {
    if (!id.is_valid() || id.index >= mRegistry.size()) {
        return core::make_error(module_error::INVALID_ID, "module id {} does not name a module", id);
    }
    module_record &record = mRegistry.record_at(id.index);
    if (record.id.generation != id.generation) {
        return core::make_error(
          module_error::STALE_ID,
          "module id {} is stale: module '{}' is now {}",
          id,
          record.manifest.name,
          record.id
        );
    }
    if (record.state == module_state::FAULTED) {
        // detach_record stores the fault already worded as "module 'x' is faulted: ..."; wrapping it
        // again would nest the text once more on every refused request.
        if (record.lastError.is(module_error::FAULTED)) {
            return record.lastError;
        }
        return core::make_error(
          module_error::FAULTED,
          "module '{}' is faulted: {}",
          record.manifest.name,
          record.lastError.message()
        );
    }
    return &record;
}

void module_manager::remember_rejection(const std::filesystem::path &manifestPath, const result<module_id> &added) {
    const std::span<const module_id> registered = mRegistry.all();
    const bool isRegistered = std::any_of(registered.begin(), registered.end(), [&](module_id id) {
        return is_same_path(mRegistry.root_directory(id), manifestPath.parent_path());
    });
    const auto known = std::find_if(mRejections.begin(), mRejections.end(), [&](const discover_rejection &rejection) {
        return is_same_path(rejection.manifest, manifestPath);
    });
    if (isRegistered || added.has_value() || added.get_error().is(module_error::MANIFEST_NOT_FOUND)) {
        if (known != mRejections.end()) {
            mRejections.erase(known);
        }
    } else if (known != mRejections.end()) {
        known->reason = added.get_error();
    } else {
        mRejections.push_back({manifestPath, added.get_error()});
    }
}

result<module_id> module_manager::register_manifest(
  module_manifest manifest,
  const std::filesystem::path &rootDirectory,
  const static_module_desc *staticDesc
) {
    const string_id name(manifest.name);
    if (mRegistry.find(name).is_valid()) {
        return core::make_error(
          module_error::DUPLICATE_NAME,
          "a module named '{}' is already registered",
          manifest.name
        );
    }

    module_record &record = mRegistry.add_record(name);
    record.manifest = std::move(manifest);
    record.rootDirectory = rootDirectory;
    record.staticDesc = staticDesc;

    if (!has_flag(record.manifest.platforms, host_platform_flag())) {
        record.state = module_state::SKIPPED;
        CONJURE_LOG_INFO(
          LOG_MODULES,
          "module '{}' skipped: supports {} only",
          record.manifest.name,
          to_string(record.manifest.platforms)
        );
        return record.id;
    }

    if (staticDesc == nullptr && !record.manifest.binary.empty()) {
        record.binaryPath = module_binary_path(record.manifest, rootDirectory, host_binary_triplet(mDesc.binaryConfig));
    }
    record.state = module_state::DISCOVERED;
    CONJURE_LOG_DEBUG(
      LOG_MODULES,
      "registered module '{}' {} ({})",
      record.manifest.name,
      record.manifest.version,
      staticDesc != nullptr ? "static" : path_text(rootDirectory)
    );
    return record.id;
}


/*===========================================================================*/
/*===========================================================================*/
// Private methods: loading

result<void> module_manager::load_one(module_record &record) {
    CONJURE_ASSERT(record.is_loadable(), "load_one: module '{}' is {}", record.manifest.name, record.state);
    if (record.state == module_state::LOADED) {
        return core::make_error(module_error::ALREADY_LOADED, "module '{}' is already loaded", record.manifest.name);
    }
    const nested_load_scope outer(mLoading, mLoadRefusal);

    conjure_module_entry_fn entry = nullptr;
    if (record.staticDesc != nullptr) {
        entry = record.staticDesc->entry;
    } else if (!record.binaryPath.empty()) {
        const result<std::filesystem::path> shadowDirectory = shadow_directory_for(mDesc, mShadowInstance, record);
        if (!shadowDirectory.has_value()) {
            fail_record(record, shadowDirectory.get_error());
            return shadowDirectory.get_error();
        }
        result<modules::detail::opened_binary> opened = modules::detail::open_module_binary(
          record.manifest,
          record.binaryPath,
          mDesc,
          shadowDirectory.value(),
          record.loadCount + 1
        );
        if (!opened.has_value()) {
            fail_record(record, opened.get_error());
            return opened.get_error();
        }
        if (mDesc.keepBinariesResident && record.library.is_loaded()) {
            // dynamic_library's move assignment would unload the handle it replaces; the debug aid
            // promises the earlier image (and its shadow copy) stays until the manager is destroyed.
            resident_binary resident = {};
            resident.library = std::move(record.library);
            resident.loadedBinaryPath = std::move(record.loadedBinaryPath);
            record.residentBinaries.push_back(std::move(resident));
        }
        record.library = std::move(opened->library);
        record.loadedBinaryPath = std::move(opened->loadedPath);
        entry = opened->entry;
    }

    record.context = std::make_unique<module_context>(
      record.id,
      mDesc.host,
      mDesc.engineVersion,
      record.manifest,
      record.rootDirectory,
      mServices
    );
    record.registrations = {};
    record.registrations.managedAssemblies = record.manifest.managedAssemblies;

    if (entry != nullptr) {
        module_registrar registrar(record.registrations);
        record.context->begin_entry(registrar);
        mLoading = record.id;
        const u32 status = entry(record.context.get());
        record.context->end_entry();
        if (!mLoadRefusal.empty()) {
            // A host service refused the module during its entry (refuse_loading): one more reason it failed.
            record.registrations.errors.push_back(std::exchange(mLoadRefusal, {}));
        }

        if (status != static_cast<u32>(module_entry_status::OK) || !record.registrations.errors.empty()) {
            std::string reasons = {};
            for (const std::string &reason : record.registrations.errors) {
                if (!reasons.empty()) {
                    reasons.append("; ");
                }
                reasons.append(reason);
            }
            if (reasons.empty()) {
                reasons = std::format("the entry returned status {}", status);
            }
            error failure = core::make_error(
              module_error::ENTRY_FAILED,
              "module '{}' entry failed: {}",
              record.manifest.name,
              reasons
            );
            mLoading = {};
            close_binary(record);
            fail_record(record, failure);
            return failure;
        }
    }

    for (module_consumer *consumer : mConsumers) {
        const result<void> validated = consumer->validate(record.id, record.registrations, mRegistry);
        if (!validated.has_value()) {
            error failure = core::make_error(
              module_error::REGISTRATION_CONFLICT,
              "consumer '{}' rejected module '{}': {}",
              consumer->name(),
              record.manifest.name,
              validated.get_error().message()
            );
            mLoading = {};
            close_binary(record);
            fail_record(record, failure);
            return failure;
        }
    }
    for (module_consumer *consumer : mConsumers) {
        consumer->attach(record.id, *record.context, record.registrations);
    }

    record.state = module_state::LOADED;
    record.loadOrder = mNextLoadOrder;
    ++mNextLoadOrder;
    ++record.loadCount;
    record.lastError = {};
    mRegistry.append_load_order(record.id);
    link_dependencies(record);

    const bool restored = record.pendingSnapshot != nullptr;
    if (restored) {
        for (module_consumer *consumer : mConsumers) {
            consumer->restore(record.id, *record.pendingSnapshot);
        }
        record.pendingSnapshot.reset();
    }

    if (record.registrations.lifecycle.onActivated != nullptr) {
        record.registrations.lifecycle.onActivated(*record.context);
    }
    mLoading = {};
    if (!mLoadRefusal.empty()) {
        return take_back_refused(record, std::exchange(mLoadRefusal, {}), restored);
    }
    CONJURE_LOG_INFO(
      LOG_MODULES,
      "loaded module '{}' {} ({} extension record(s))",
      record.manifest.name,
      record.manifest.version,
      record.registrations.extensions.size()
    );
    mEvents->publish(module_loaded_event{record.id});
    return {};
}

result<void> module_manager::take_back_refused(module_record &record, std::string_view reason, bool keepSnapshot) {
    // The load had succeeded, so the module goes out as an unload takes it out: its onDeactivating answers the
    // onActivated that ran, the consumers detach, and close_binary lets the listeners drop what points into the
    // library. It ends FAILED with the reason, not UNLOADED, and nobody was told that it had loaded.
    error failure = core::make_error(
      module_error::ENTRY_FAILED,
      "module '{}' was refused while it loaded: {}",
      record.manifest.name,
      reason
    );
    // A load that gave a reload's snapshot back takes one again, so that the consumers keep what they keep across a
    // reload (the ECS consumer its component values): like every failed reload, it loses nothing, and the next
    // successful load restores it.
    std::unique_ptr<reload_context> snapshot = keepSnapshot ? std::make_unique<reload_context>() : nullptr;
    detach_record(record, keepSnapshot, snapshot.get());
    if (record.state == module_state::FAULTED) {
        // A consumer kept live uses: the record says so, and the binary stays resident (detach_record).
        CONJURE_LOG_ERROR(LOG_MODULES, "{}", failure.message());
        return record.lastError;
    }
    close_binary(record);
    unlink_dependencies(record);
    mRegistry.remove_load_order(record.id);
    record.pendingSnapshot = std::move(snapshot);
    // The id stays, as after every other failed load: whoever asked for the load reads the reason under it.
    fail_record(record, failure);
    return failure;
}

result<void> module_manager::load_resolved(const std::vector<module_id> &order, bool stopAtFailure) {
    result<void> first = {};
    for (const module_id id : order) {
        module_record *record = mRegistry.record(id);
        if (record == nullptr || record->state == module_state::LOADED) {
            continue;
        }

        // Resolution ran once up front; a dependency that failed while loading (its entry, a
        // consumer veto, a missing binary) fails its dependents here so none of them loads alone.
        result<void> loaded = {};
        const module_record *failedDependency = failed_dependency_of(*record);
        if (failedDependency != nullptr) {
            loaded = core::make_error(
              module_error::DEPENDENCY_FAILED,
              "module '{}' depends on '{}', which failed to load: {}",
              record->manifest.name,
              failedDependency->manifest.name,
              failedDependency->lastError.message()
            );
            fail_record(*record, loaded.get_error());
        } else {
            // RESOLVED is set only now, so a load that stops early leaves the untouched remainder in
            // the state it had before instead of a stale "about to load".
            record->state = module_state::RESOLVED;
            loaded = load_one(*record);
        }
        if (loaded.has_value()) {
            continue;
        }
        if (first.has_value()) {
            first = loaded.get_error();
        }
        if (stopAtFailure) {
            return first;
        }
    }
    return first;
}

const module_record *module_manager::failed_dependency_of(const module_record &record) const noexcept {
    for (const module_dependency &dependency : record.manifest.dependencies) {
        if (dependency.optional) {
            continue;
        }
        const module_record *dependencyRecord = mRegistry.record(mRegistry.find(string_id(dependency.name)));
        if (dependencyRecord != nullptr && dependencyRecord->state != module_state::LOADED) {
            return dependencyRecord;
        }
    }
    return nullptr;
}

void module_manager::fail_record(module_record &record, error failure) {
    record.state = module_state::FAILED;
    record.lastError = std::move(failure);
    CONJURE_LOG_ERROR(LOG_MODULES, "module '{}' failed to load: {}", record.manifest.name, record.lastError.message());
    mEvents->publish(module_load_failed_event{record.id, record.lastError});
}

void module_manager::close_binary(module_record &record) {
    record.context.reset();
    record.registrations = {};
    if (mDesc.keepBinariesResident) {
        return;
    }
    if (record.library.is_loaded()) {
        // Every close of a library passes here: listeners drop what still points into it (the engine's queued
        // main-thread tasks, issue #354) while its code is mapped.
        mEvents->publish(module_binary_closing_event{record.id});
    }
    record.library.unload();
    modules::detail::remove_shadow_copy(record.loadedBinaryPath);
    record.loadedBinaryPath.clear();
}

void module_manager::link_dependencies(module_record &record) {
    for (const module_dependency &dependency : record.manifest.dependencies) {
        const module_id dependencyId = mRegistry.find(string_id(dependency.name));
        module_record *dependencyRecord = mRegistry.record(dependencyId);
        if (dependencyRecord == nullptr || dependencyRecord->state != module_state::LOADED) {
            continue;
        }
        record.dependencies.push_back(dependencyId);
        dependencyRecord->dependents.push_back(record.id);
    }

    // An optional dependency may become LOADED after its dependent did; the dependent may already
    // be using it (services, owner_of), so the link is made in both directions here as well, which
    // keeps HAS_DEPENDENTS and the reload cascade honest whichever side loaded first.
    for (const module_id loadedId : mRegistry.load_order()) {
        module_record *dependent = mRegistry.record(loadedId);
        if (dependent == nullptr || dependent == &record) {
            continue;
        }
        const bool alreadyLinked =
          std::find(dependent->dependencies.begin(), dependent->dependencies.end(), record.id)
          != dependent->dependencies.end();
        if (alreadyLinked) {
            continue;
        }
        for (const module_dependency &dependency : dependent->manifest.dependencies) {
            if (dependency.name != record.manifest.name) {
                continue;
            }
            dependent->dependencies.push_back(record.id);
            record.dependents.push_back(dependent->id);
            break;
        }
    }
}

void module_manager::unlink_dependencies(module_record &record) {
    for (const module_id dependencyId : record.dependencies) {
        module_record *dependencyRecord = mRegistry.record(dependencyId);
        if (dependencyRecord == nullptr) {
            continue;
        }
        small_vector<module_id, 8> &dependents = dependencyRecord->dependents;
        dependents.erase(std::remove(dependents.begin(), dependents.end(), record.id), dependents.end());
    }
    record.dependencies.clear();

    // Dependents linked late (an optional dependency loaded after them) drop their side too, so a
    // later load of this module links them again from a clean slate.
    for (const module_id dependentId : record.dependents) {
        module_record *dependentRecord = mRegistry.record(dependentId);
        if (dependentRecord == nullptr) {
            continue;
        }
        small_vector<module_id, 8> &dependencies = dependentRecord->dependencies;
        dependencies.erase(std::remove(dependencies.begin(), dependencies.end(), record.id), dependencies.end());
    }
    record.dependents.clear();
}


/*===========================================================================*/
/*===========================================================================*/
// Private methods: unloading and reloading

result<void> module_manager::precheck_unload(module_record &record, unload_policy policy) {
    for (const module_id dependent : record.dependents) {
        const module_record *dependentRecord = mRegistry.record(dependent);
        if (dependentRecord != nullptr && dependentRecord->state == module_state::LOADED) {
            return core::make_error(
              module_error::HAS_DEPENDENTS,
              "module '{}' cannot unload: loaded module(s) depend on it ({})",
              record.manifest.name,
              join_names(mRegistry, record.dependents)
            );
        }
    }
    for (module_consumer *consumer : mConsumers) {
        CONJURE_TRY(consumer->can_detach(record.id, policy));
    }
    return {};
}

void module_manager::detach_record(module_record &record, bool reloading, reload_context *snapshot) {
    if (record.registrations.lifecycle.onDeactivating != nullptr) {
        record.registrations.lifecycle.onDeactivating(*record.context);
    }
    mEvents->publish(module_unloading_event{record.id, reloading});

    for (auto iterator = mConsumers.rbegin(); iterator != mConsumers.rend(); ++iterator) {
        (*iterator)->detach(record.id, snapshot);
    }
    mRegistry.forget_ownership(record.id);

    // A consumer that still reports live users after detach left the engine in an unknown state:
    // the record becomes FAULTED and its binary stays resident for the process lifetime, because a
    // leaked library beats closing one whose code may still be referenced.
    for (module_consumer *consumer : mConsumers) {
        const u32 remaining = consumer->live_use_count(record.id);
        CONJURE_ASSERT(
          remaining == 0,
          "consumer '{}' still has {} live use(s) of module '{}' after detach",
          consumer->name(),
          remaining,
          record.manifest.name
        );
        if (remaining == 0) {
            continue;
        }
        record.state = module_state::FAULTED;
        record.lastError = core::make_error(
          module_error::FAULTED,
          "module '{}' is faulted: consumer '{}' kept {} live use(s) after detach; the binary stays resident",
          record.manifest.name,
          consumer->name(),
          remaining
        );
        CONJURE_LOG_ERROR(LOG_MODULES, "{}", record.lastError.message());
        record.context.reset();
        record.registrations = {};
        unlink_dependencies(record);
        mRegistry.remove_load_order(record.id);
        return;
    }

    record.context.reset();
    record.registrations = {};
}

result<void> module_manager::unload_checked(module_record &record) {
    detach_record(record, false, nullptr);
    if (record.state == module_state::FAULTED) {
        return record.lastError;
    }

    close_binary(record);
    const module_id oldId = record.id;
    unlink_dependencies(record);
    mRegistry.remove_load_order(oldId);
    mRegistry.retire_generation(record);
    record.state = module_state::UNLOADED;

    CONJURE_LOG_INFO(LOG_MODULES, "unloaded module '{}'", record.manifest.name);
    mEvents->publish(module_unloaded_event{oldId, record.name});
    return {};
}

void module_manager::collect_reload_cascade(module_record &record, std::vector<module_id> &cascade) const {
    std::vector<module_id> pending = {record.id};
    while (!pending.empty()) {
        const module_id current = pending.back();
        pending.pop_back();
        if (std::find(cascade.begin(), cascade.end(), current) != cascade.end()) {
            continue;
        }
        cascade.push_back(current);
        for (const module_id dependent : mRegistry.dependents(current)) {
            if (mRegistry.is_valid(dependent) && mRegistry.state(dependent) == module_state::LOADED) {
                pending.push_back(dependent);
            }
        }
    }

    // Reverse load order: dependents detach before what they depend on.
    std::sort(cascade.begin(), cascade.end(), [this](module_id left, module_id right) {
        return mRegistry.record(left)->loadOrder > mRegistry.record(right)->loadOrder;
    });
}

result<void> module_manager::reload_full(const std::vector<module_id> &cascade) {
    for (const module_id id : cascade) {
        module_record &record = *mRegistry.record(id);
        std::unique_ptr<reload_context> snapshot = std::make_unique<reload_context>();
        detach_record(record, true, snapshot.get());
        if (record.state == module_state::FAULTED) {
            return record.lastError;
        }
        close_binary(record);
        unlink_dependencies(record);
        mRegistry.remove_load_order(id);
        record.pendingSnapshot = std::move(snapshot);
        record.state = module_state::UNLOADED;
    }

    for (auto iterator = cascade.rbegin(); iterator != cascade.rend(); ++iterator) {
        module_record &record = *mRegistry.record(*iterator);
        CONJURE_TRY(load_one(record));
    }
    return {};
}

result<void> module_manager::reload_managed(const std::vector<module_id> &cascade) {
    // The lifecycle callbacks bracket the managed side exactly as they bracket a FULL reload
    // (07_modules.md 3.5): the module sees its scripts go away and come back.
    for (const module_id id : cascade) {
        module_record &record = *mRegistry.record(id);
        std::unique_ptr<reload_context> snapshot = std::make_unique<reload_context>();
        if (record.registrations.lifecycle.onDeactivating != nullptr) {
            record.registrations.lifecycle.onDeactivating(*record.context);
        }
        mEvents->publish(module_unloading_event{id, true});
        for (auto iterator = mConsumers.rbegin(); iterator != mConsumers.rend(); ++iterator) {
            if ((*iterator)->participates_in_managed_reload()) {
                (*iterator)->detach(id, snapshot.get());
            }
        }
        record.pendingSnapshot = std::move(snapshot);
    }

    for (auto iterator = cascade.rbegin(); iterator != cascade.rend(); ++iterator) {
        module_record &record = *mRegistry.record(*iterator);
        for (module_consumer *consumer : mConsumers) {
            if (!consumer->participates_in_managed_reload()) {
                continue;
            }
            consumer->attach(record.id, *record.context, record.registrations);
            consumer->restore(record.id, *record.pendingSnapshot);
        }
        record.pendingSnapshot.reset();
        if (record.registrations.lifecycle.onActivated != nullptr) {
            record.registrations.lifecycle.onActivated(*record.context);
        }
        mEvents->publish(module_loaded_event{record.id});
    }
    return {};
}


/*===========================================================================*/
/*===========================================================================*/
// Private methods: request queue

void module_manager::enqueue(pending_operation operation) {
    CONJURE_ASSERT(jobs::is_main_thread(), "module_manager::request_* must run on the main thread");
    if (!jobs::is_main_thread()) {
        return;
    }
    mPending.push_back(operation);
    mHasPending.store(true, std::memory_order_relaxed);
}

void module_manager::apply_one(const pending_operation &operation) {
    if (!mRegistry.is_valid(operation.id)) {
        CONJURE_LOG_WARN(
          LOG_MODULES,
          "dropping a pending module request for the stale or invalid id {}",
          operation.id
        );
        return;
    }

    result<void> outcome = {};
    switch (operation.kind) {
        case pending_kind::LOAD:
            outcome = load(operation.id);
            break;
        case pending_kind::UNLOAD:
            outcome = unload(operation.id, operation.policy);
            break;
        case pending_kind::RELOAD:
            outcome = reload(operation.id, operation.scope);
            break;
    }
    if (outcome.has_value()) {
        return;
    }

    // Load failures are already logged and stored by fail_record; refusals of the other kinds are
    // recorded here so the editor's module panel can show them next to the module. A FAULTED module
    // keeps the fault that put it there as its last error.
    module_record *record = mRegistry.record(operation.id);
    if (record != nullptr && record->state != module_state::FAILED) {
        if (record->state != module_state::FAULTED) {
            record->lastError = outcome.get_error();
        }
        CONJURE_LOG_WARN(
          LOG_MODULES,
          "pending module request for '{}' refused: {}",
          record->manifest.name,
          outcome.get_error().message()
        );
    }
}
