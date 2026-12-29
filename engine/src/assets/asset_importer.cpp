#include "conjure/assets/asset_importer.h"
#include "conjure/assets/asset_database.h"
#include "conjure/assets/log_category.h"

#include "conjure/core/assert.h"
#include "conjure/core/jobs/main_thread.h"
#include "conjure/core/log.h"
#include "conjure/core/string_utils.h"
#include "conjure/core/vfs/path_utils.h"

#include <algorithm>
#include <format>
#include <mutex>
#include <shared_mutex>
#include <string>
#include <string_view>
#include <utility>

using namespace conjure;
using namespace conjure::assets;

/*===========================================================================*/
/*===========================================================================*/
// sub_asset_table

sub_asset_table::sub_asset_table() {}

sub_asset_table::sub_asset_table(std::vector<sub_asset_entry> existing) :
    mEntries(std::move(existing)) {}

sub_asset_table::~sub_asset_table() {}

asset_id sub_asset_table::id_for(std::string_view subPath) {
    const std::scoped_lock lock(mMutex);
    for (const sub_asset_entry &entry : mEntries) {
        if (entry.subPath == subPath) {
            return entry.id;
        }
    }
    const asset_id allocated = asset_id::generate();
    mEntries.push_back(sub_asset_entry{std::string(subPath), allocated});
    mChanged = true;
    return allocated;
}

bool sub_asset_table::contains(std::string_view subPath) const {
    const std::scoped_lock lock(mMutex);
    return std::ranges::find(mEntries, subPath, &sub_asset_entry::subPath) != mEntries.end();
}

std::vector<sub_asset_entry> sub_asset_table::entries() const {
    std::vector<sub_asset_entry> copy = {};
    {
        const std::scoped_lock lock(mMutex);
        copy = mEntries;
    }
    std::sort(copy.begin(), copy.end(), [](const sub_asset_entry &a, const sub_asset_entry &b) {
        return a.subPath < b.subPath;
    });
    return copy;
}

bool sub_asset_table::changed() const {
    const std::scoped_lock lock(mMutex);
    return mChanged;
}

/*===========================================================================*/
/*===========================================================================*/
// import_context

import_context::import_context(
  core::vfs::file_system &fileSystem,
  std::string assetPath,
  std::string filePath,
  std::span<const std::byte> sourceBytes,
  core::json::value settings,
  std::string platform,
  const asset_id &primaryId,
  sub_asset_table &subAssets,
  asset_path_resolver resolver,
  asset_source_reader sources
) :
    mFileSystem(&fileSystem),
    mAssetPath(std::move(assetPath)),
    mFilePath(std::move(filePath)),
    mSourceBytes(sourceBytes),
    mSettings(settings),
    mPlatform(std::move(platform)),
    mPrimaryId(primaryId),
    mSubAssets(&subAssets),
    mResolver(std::move(resolver)),
    mSources(std::move(sources)) {}

import_context::~import_context() {}

core::result<std::vector<std::byte>> import_context::read_side_file(std::string_view path) {
    const std::optional<asset_path_parts> parts = split_asset_path(mAssetPath);
    std::string filePath = {};
    std::string sidePath = {};
    bool otherMount = false;
    if (path.find("://") != std::string_view::npos) {
        const std::optional<asset_path_parts> named = split_asset_path(path);
        const std::string relative = named ? core::vfs::path_utils::normalize(named->relativePath) : std::string();
        if (relative.empty() || relative == "." || relative.starts_with("..")) {
            return core::make_error(
              core::error_code::INVALID_ARGUMENT,
              std::format("'{}', a side file of '{}', is no path inside a mount", path, mAssetPath)
            );
        }
        sidePath = make_asset_path(named->mount, relative);
        otherMount = !parts.has_value() || parts->mount != named->mount;
        if (!otherMount) {
            // The mount's root: the source's file path less its place in the mount.
            const std::string source = core::vfs::path_utils::normalize(mFilePath);
            const std::string place = core::vfs::path_utils::normalize(parts->relativePath);
            const std::string_view root =
              source.ends_with(place) ? std::string_view(source).substr(0, source.size() - place.size()) : "";
            filePath = core::vfs::path_utils::normalize(core::vfs::path_utils::join(root, relative));
        }
    } else {
        const std::string_view directory = core::vfs::path_utils::parent(mFilePath);
        filePath = core::vfs::path_utils::normalize(core::vfs::path_utils::join(directory, path));
        sidePath = asset_path_of(path).value_or(filePath);
    }

    // Side files are recorded by asset path so the database can hash and watch them; a missing
    // one too, so that its appearance re-imports the source whose import failed for want of it.
    add_side_file(sidePath);

    if (otherMount && !mSources) {
        return core::make_error(
          assets_error::IO_ERROR,
          std::format("cannot read side file '{}' of '{}': its mount is not here", path, mAssetPath)
        );
    }
    core::result<std::vector<std::byte>> bytes = otherMount ? mSources(sidePath) : mFileSystem->read_file(filePath);
    if (!bytes.has_value()) {
        const bool missing = bytes.get_error().generic_code() == core::error_code::NOT_FOUND;
        return core::make_error(
          missing ? assets_error::NOT_FOUND : assets_error::IO_ERROR,
          std::format("cannot read side file '{}' of '{}': {}", path, mAssetPath, bytes.get_error().message())
        );
    }
    return bytes;
}

asset_id import_context::sub_asset_id(std::string_view subPath) {
    CONJURE_ASSERT(!subPath.empty(), "sub_asset_id needs a non-empty sub path");
    if (subPath.empty()) {
        return asset_id();
    }
    return mSubAssets->id_for(subPath);
}

bool import_context::has_sub_asset(std::string_view subPath) const {
    return mSubAssets->contains(subPath);
}

std::optional<asset_id> import_context::find_asset_by_path(std::string_view path) const {
    if (!mResolver) {
        return std::nullopt;
    }
    const std::optional<std::string> assetPath = asset_path_of(path);
    return assetPath.has_value() ? mResolver(*assetPath) : std::nullopt;
}

void import_context::watch_path(std::string_view path) {
    std::optional<std::string> assetPath = asset_path_of(path);
    if (assetPath.has_value()) {
        add_side_file(std::move(*assetPath));
    }
}

void import_context::add_warning(std::string message) {
    mWarnings.push_back(std::move(message));
}

std::optional<std::string> import_context::asset_path_of(std::string_view path) const {
    if (path.find("://") != std::string_view::npos) {
        return std::string(path);
    }
    const std::optional<asset_path_parts> parts = split_asset_path(mAssetPath);
    if (!parts.has_value()) {
        return std::nullopt;
    }
    const std::string_view assetDirectory = core::vfs::path_utils::parent(parts->relativePath);
    return make_asset_path(
      parts->mount,
      core::vfs::path_utils::normalize(core::vfs::path_utils::join(assetDirectory, path))
    );
}

void import_context::add_side_file(std::string assetPath) {
    if (std::find(mSideFiles.begin(), mSideFiles.end(), assetPath) == mSideFiles.end()) {
        mSideFiles.push_back(std::move(assetPath));
        std::sort(mSideFiles.begin(), mSideFiles.end());
    }
}

/*===========================================================================*/
/*===========================================================================*/
// asset_importer

asset_importer::asset_importer() {}

asset_importer::~asset_importer() {}

bool asset_importer::never_packed() const noexcept {
    return false;
}

core::json::document asset_importer::default_settings() const {
    return core::json::document::object();
}

core::json::document asset_importer::describe_settings() const {
    return core::json::document::array();
}

core::result<std::vector<import_fact>> asset_importer::describe_cooked(core::vfs::file *, u64, u64) const {
    return std::vector<import_fact>{};
}

/*===========================================================================*/
/*===========================================================================*/
// importer_registry

// Jobs may still be queued when a game module unloads. A reader retains the gate, never the module's
// importer. Only an active virtual call delays removal. A later registration gets its own gate.
struct importer_registry::registration {
    std::shared_mutex mutex = {};
    std::unique_ptr<asset_importer> importer = {};

    void retire() {
        const std::unique_lock lock(mutex);
        importer.reset();
    }
};

importer_registry::importer_registry() {}

importer_registry::~importer_registry() {
    for (const auto &entry : mImporters) {
        entry->retire();
    }
}

core::result<void> importer_registry::register_importer(std::unique_ptr<asset_importer> importer) {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "importer_registry::register_importer is main-thread only");

    if (importer == nullptr) {
        return core::error(core::error_code::INVALID_ARGUMENT, "importer is null");
    }
    const std::string_view id = importer->id();
    if (id.empty()) {
        return core::error(core::error_code::INVALID_ARGUMENT, "importer has an empty id");
    }
    if (find(id) != nullptr) {
        return core::error(core::error_code::ALREADY_EXISTS, std::format("importer '{}' is already registered", id));
    }

    // Two importers claiming one extension is legal but never silent: the first registered stays the
    // importer by extension (find_for_path, find_for_extension) and the second applies only where a .meta
    // names it. Without the line a whole file type quietly goes to whichever module registered first
    // (code sweep F137: every glTF model became a collision mesh).
    for (const std::string_view extension : importer->extensions()) {
        const asset_importer *owner = find_for_extension(extension);
        if (owner != nullptr) {
            CONJURE_LOG_WARN(
              LOG_ASSETS,
              "importer '{}' claims '{}', which '{}' already imports: '{}' stays the importer by extension and "
              "'{}' applies only to a file whose .meta names it",
              id,
              extension,
              owner->id(),
              owner->id(),
              id
            );
        }
    }

    CONJURE_LOG_DEBUG(LOG_ASSETS, "registered importer '{}' (version {})", id, importer->version());
    mView.push_back(importer.get());
    auto entry = std::make_shared<registration>();
    entry->importer = std::move(importer);
    mImporters.push_back(std::move(entry));
    return core::status::success();
}

core::result<void> importer_registry::unregister_importer(std::string_view id) {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "importer_registry::unregister_importer is main-thread only");

    const auto found = std::find_if(mImporters.begin(), mImporters.end(), [id](const auto &candidate) {
        return candidate->importer->id() == id;
    });
    if (found == mImporters.end()) {
        return core::error(core::error_code::NOT_FOUND, std::format("importer '{}' is not registered", id));
    }
    if (export_reading()) {
        return core::error(core::error_code::INVALID_STATE, "an export still uses the registered importers");
    }
    if (imports_in_flight() > 0) {
        return core::error(core::error_code::INVALID_STATE, "imports are in flight");
    }

    mView.erase(mView.begin() + (found - mImporters.begin()));
    (*found)->retire();
    mImporters.erase(found);
    return core::status::success();
}

cooked_fact_reader importer_registry::fact_reader(std::string_view id) const {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "importer_registry::fact_reader is main-thread only");
    for (const auto &entry : mImporters) {
        if (entry->importer->id() == id) {
            return [entry](core::vfs::file &file, u64 offset, u64 size) -> core::result<std::vector<import_fact>> {
                const std::shared_lock lock(entry->mutex);
                if (entry->importer == nullptr) {
                    return core::error(core::error_code::NOT_FOUND, "the importer is no longer registered");
                }
                return entry->importer->describe_cooked(&file, offset, size);
            };
        }
    }
    return {};
}

const asset_importer *importer_registry::find(std::string_view id) const noexcept {
    for (const asset_importer *importer : mView) {
        if (importer->id() == id) {
            return importer;
        }
    }
    return nullptr;
}

const asset_importer *importer_registry::find_for_extension(std::string_view extension) const noexcept {
    std::string_view wanted = extension;
    if (!wanted.empty() && wanted.front() == '.') {
        wanted.remove_prefix(1);
    }
    if (wanted.empty()) {
        return nullptr;
    }
    for (const asset_importer *importer : mView) {
        for (const std::string_view candidate : importer->extensions()) {
            std::string_view bare = candidate;
            if (!bare.empty() && bare.front() == '.') {
                bare.remove_prefix(1);
            }
            if (core::str::iequals(bare, wanted)) {
                return importer;
            }
        }
    }
    return nullptr;
}

const asset_importer *importer_registry::find_for_path(std::string_view path) const noexcept {
    const std::string_view name = core::vfs::path_utils::filename(path);
    const asset_importer *best = nullptr;
    usize bestLength = 0;
    for (const asset_importer *importer : mView) {
        for (const std::string_view suffix : importer->extensions()) {
            if (suffix.empty() || name.size() <= suffix.size()) {
                continue;
            }
            // The match starts at the dot before the extension: part of the suffix when it was registered
            // with one, the character before it otherwise. Index 0 is never that dot, since a leading dot
            // belongs to the name (path_utils), so a suffix never consumes the whole file name.
            const bool dotted = suffix.front() == '.';
            const usize start = name.size() - suffix.size() - (dotted ? 0u : 1u);
            if (start == 0 || (!dotted && name[start] != '.')) {
                continue;
            }
            const std::string_view tail = name.substr(dotted ? start : start + 1);
            const usize matched = name.size() - start;     // dot included, so both spellings compare alike
            if (matched > bestLength && core::str::iequals(tail, suffix)) {
                best = importer;
                bestLength = matched;
            }
        }
    }
    return best;
}

std::span<const asset_importer *const> importer_registry::importers() const noexcept {
    return mView;
}

void importer_registry::begin_imports() noexcept {
    mImportsInFlight.fetch_add(1, std::memory_order_acq_rel);
}

void importer_registry::end_imports() noexcept {
    CONJURE_ASSERT(imports_in_flight() > 0, "end_imports without begin_imports");
    if (imports_in_flight() == 0) {
        return;
    }
    mImportsInFlight.fetch_sub(1, std::memory_order_acq_rel);
}
