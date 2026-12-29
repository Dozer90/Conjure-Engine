#include "conjure/assets/asset_cooker.h"

#include "conjure/assets/asset_importer.h"
#include "conjure/assets/asset_meta.h"
#include "conjure/assets/asset_type_registry.h"

#include "conjure/core/assert.h"
#include "conjure/core/jobs/main_thread.h"
#include "conjure/core/process.h"
#include "conjure/core/vfs/memory_file_system.h"

#include <algorithm>
#include <format>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <utility>

using namespace conjure;
using namespace conjure::assets;

namespace {
    namespace vfs = core::vfs;
    using bytes = std::vector<std::byte>;

    // A rename or deletion leaves the handle readable. In particular, a later import replacing the cache
    // entry of the same UUID cannot change the blob whose header we checked during the scan.
    class pinned_reader final : public vfs::file {
        private:
            std::shared_ptr<file> mFile;

        public:
            explicit pinned_reader(std::shared_ptr<file> source) :
                mFile(std::move(source)) {}

            core::result<usize> read_at(u64 offset, std::span<std::byte> out) override {
                return mFile->read_at(offset, out);
            }

            u64 size() const noexcept override {
                return mFile->size();
            }
    };

    struct scanned_file {
        vfs::file_stat stat = {};
        std::optional<u64> hash = {};
    };

    struct pending_meta {
        std::string path = {};
        std::optional<bytes> previous = {};
    };

    bool matches_scan(const vfs::file_stat &now, const vfs::file_stat &expected) {
        return now.isRegular && now.size == expected.size && now.writeTimeNanoseconds == expected.writeTimeNanoseconds;
    }

    core::result<bytes> contents(vfs::file &file) {
        bytes data(static_cast<usize>(file.size()));
        CONJURE_TRY_ASSIGN(const usize count, file.read_at(0, data));
        if (count != data.size()) {
            return core::error(core::error_code::IO_FAILURE, "short read during export");
        }
        return data;
    }

    // One layer per distinct mounted file system. Once the scan is sealed, its source map is immutable while
    // import jobs read it. All staged blobs, log files and snapshot writes belong to the private layer.
    class cook_files final : public vfs::file_system {
        private:
            static constexpr u64 SMALL_FILE = 64 * 1024;
            file_system &mLive;
            const cook_control &mControl;
            std::string mCache;
            vfs::memory_file_system mPrivate = {};
            std::map<std::string, scanned_file, std::less<>> mSources = {};
            std::map<std::string, std::shared_ptr<vfs::file>, std::less<>> mBlobs = {};
            std::map<std::string, vfs::file_stat, std::less<>> mOverflow = {};
            u64 mHandleBudget = 0;
            std::vector<pending_meta> mMetas = {};
            std::mutex mMutex = {};
            std::string mChanged = {};
            bool mSealed = false;

            // Called with the lock held. The caller names the source of a changed cache entry after cooking.
            core::error changed_file(std::string_view path) {
                if (mChanged.empty()) {
                    mChanged = path;
                }
                return core::error(core::error_code::INVALID_STATE, "source changed during export");
            }

            core::result<bytes> read_source(std::string_view path) {
                const auto source = mSources.find(path);
                if (source == mSources.end()) {
                    return core::error(core::error_code::NOT_FOUND, std::format("no file '{}'", path));
                }
                auto &item = source->second;
                auto data = mLive.read_file(path);
                if (!data) {
                    if (mSealed) {
                        const auto now = mLive.stat(path);
                        if (data.get_error().is(core::error_code::NOT_FOUND) ||
                            (now && !matches_scan(*now, item.stat))) {
                            const std::lock_guard lock(mMutex);
                            return changed_file(path);
                        }
                    }
                    return data.get_error();
                }
                const u64 hash = hash_bytes(*data);
                if (!mSealed) {
                    // Only a file the ordinary scan read (including side files) pays for a digest here.
                    const std::lock_guard lock(mMutex);
                    item.hash = hash;
                    return data;
                }
                // Touching an unchanged source or reading a stale directory stamp cannot invalidate its bytes.
                bool different = item.hash && hash != *item.hash;
                if (!item.hash) {
                    const auto now = mLive.stat(path);
                    different = !now || !matches_scan(*now, item.stat);
                }
                if (different) {
                    const std::lock_guard lock(mMutex);
                    return changed_file(path);
                }
                return data;
            }

            // Cache header and payload can be read a long time apart. Once our share of the descriptor
            // limit is in use, check the file around the open instead of retaining another handle.
            core::result<std::unique_ptr<vfs::file>> open_blob(std::string_view path) {
                const std::lock_guard lock(mMutex);
                const auto held = mBlobs.find(path);
                if (held != mBlobs.end()) {
                    std::unique_ptr<vfs::file> reader = std::make_unique<pinned_reader>(held->second);
                    return reader;
                }
                const auto overflow = mOverflow.find(path);
                if (mSealed && overflow == mOverflow.end()) {
                    return core::error(core::error_code::NOT_FOUND, "no such blob at the scan");
                }
                if (overflow != mOverflow.end()) {
                    auto opened = mLive.open_read(path);
                    const auto now = mLive.stat(path);
                    if (!now || !matches_scan(*now, overflow->second) ||
                        (opened && (*opened)->size() != overflow->second.size)) {
                        return changed_file(path);
                    }
                    return opened;
                }
                std::optional<vfs::file_stat> before = {};
                if (mBlobs.size() >= mHandleBudget) {
                    CONJURE_TRY_ASSIGN(before, mLive.stat(path));
                }
                CONJURE_TRY_ASSIGN(auto opened, mLive.open_read(path));
                if (opened->size() <= SMALL_FILE) {
                    CONJURE_TRY_ASSIGN(const auto data, contents(*opened));
                    CONJURE_TRY(mPrivate.write_file(path, data));
                    return mPrivate.open_read(path);
                }
                if (before) {
                    const auto now = mLive.stat(path);
                    if (!now || !matches_scan(*now, *before) || opened->size() != before->size) {
                        return core::error(core::error_code::IO_FAILURE, "cache entry changed during scan");
                    }
                    mOverflow.emplace(std::string(path), *before);
                    return opened;
                }
                auto &blob = mBlobs[std::string(path)];
                blob = std::move(opened);
                std::unique_ptr<vfs::file> reader = std::make_unique<pinned_reader>(blob);
                return reader;
            }

        public:
            cook_files(file_system &live, const cook_control &control, std::string cache) :
                mLive(live),
                mControl(control),
                mCache(std::move(cache)),
                mHandleBudget(std::min(control.openFileLimit, core::open_file_limit()) / 2) {}

            void remember_hash(std::string_view path, u64 hash) {
                const auto item = mSources.find(path);
                if (item != mSources.end() && !item->second.hash) {
                    item->second.hash = hash;
                }
            }

            void seal() {
                mSealed = true;
            }

            const std::string &changed() const {
                return mChanged;
            }

            bool in_cache(std::string_view path) const {
                return !mCache.empty() && (path == mCache ||
                  (path.starts_with(mCache) && path.substr(mCache.size()).starts_with('/')));
            }

            core::status enumerate(
              std::string_view directory,
              vfs::enumerate_flags flags,
              const vfs::enumerate_callback &callback
            ) override {
                if (in_cache(directory)) {
                    return mPrivate.enumerate(directory, flags, callback);
                }
                if (mSealed) {
                    const std::string prefix = directory.empty() ? "" : std::string(directory) + "/";
                    for (const auto &[path, item] : mSources) {
                        if (path.starts_with(prefix)) {
                            callback(path, item.stat);
                        }
                    }
                    return core::status::success();
                }
                return mLive.enumerate(directory, flags, [&](std::string_view path, const vfs::file_stat &info) {
                    const auto relative = directory.empty() ? path : path.substr(directory.size() + 1);
                    if (!info.isRegular || in_cache(path) || is_left_out_of_scan(relative)) {
                        return;
                    }
                    callback(path, info);
                    mSources.try_emplace(std::string(path), scanned_file{info});
                });
            }

            core::result<bytes> read_file(std::string_view path) override {
                if (mPrivate.exists(path)) {
                    return mPrivate.read_file(path);
                }
                if (!in_cache(path)) {
                    return read_source(path);
                }
                CONJURE_TRY_ASSIGN(auto file, open_blob(path));
                return contents(*file);
            }

            core::result<std::unique_ptr<vfs::file>> open_read(std::string_view path) override {
                if (mPrivate.exists(path)) {
                    return mPrivate.open_read(path);
                }
                if (in_cache(path)) {
                    return open_blob(path);
                }
                // An open reader owns the verified bytes. A later open must check the live source again.
                CONJURE_TRY_ASSIGN(const auto data, read_source(path));
                vfs::memory_file_system copy = {};
                CONJURE_TRY(copy.write_file("source", data));
                return copy.open_read("source");
            }

            core::result<vfs::file_stat> stat(std::string_view path) override {
                if (mPrivate.exists(path)) {
                    return mPrivate.stat(path);
                }
                const auto found = mSources.find(path);
                if (found != mSources.end()) {
                    return found->second.stat;
                }
                if (mSealed) {
                    const auto overflow = mOverflow.find(path);
                    if (overflow != mOverflow.end()) {
                        return overflow->second;
                    }
                } else if (!in_cache(path) || path.ends_with(".cab")) {
                    return mLive.stat(path);
                }
                return mPrivate.stat(path);
            }

            core::status write_file(std::string_view path, std::span<const std::byte> data) override {
                return mPrivate.write_file(path, data);
            }

            core::status write_file_atomic(std::string_view path, std::span<const std::byte> data) override {
                if (is_meta_path(path) && !in_cache(path)) {
                    if (mLive.is_read_only()) {
                        return core::error(core::error_code::PERMISSION_DENIED, "the mount is read-only");
                    }
                    if (!mPrivate.exists(path)) {
                        const auto prior = mSources.find(path);
                        if (prior == mSources.end()) {
                            mMetas.push_back({std::string(path), std::nullopt});
                        } else {
                            // Keep the previous bytes only for a sidecar we intend to publish.
                            auto old = mLive.read_file(path);
                            if (old && prior->second.hash == hash_bytes(*old)) {
                                mMetas.push_back({std::string(path), std::move(old).value()});
                            }
                        }
                    }
                }
                return mPrivate.write_file_atomic(path, data);
            }

            core::status rename(std::string_view from, std::string_view to) override {
                return mPrivate.rename(from, to);
            }

            core::status remove(std::string_view path) override {
                return mPrivate.remove(path);
            }

            core::status create_directories(std::string_view path) override {
                return mPrivate.create_directories(path);
            }

            bool is_read_only() const noexcept override {
                return mLive.is_read_only();
            }

            core::status publish() {
                // Missing sidecars and newly assigned part ids must survive a second export. Never replace
                // a newer sidecar or create one beside a file that disappeared or was replaced in the meantime.
                core::status result = core::status::success();
                const auto save = [&](usize index) {
                    const auto &meta = mMetas[index];
                    const std::string &path = meta.path;
                    const auto source = path.substr(0, path.size() - 5);
                    const auto live = mLive.stat(source);
                    const auto old = mSources.find(source);
                    if (!result || !live || old == mSources.end() || !matches_scan(*live, old->second.stat)) {
                        return;
                    }
                    const auto now = mLive.read_file(path);
                    if (meta.previous ? !now || *meta.previous != *now :
                      now || !now.get_error().is(core::error_code::NOT_FOUND)) {
                        return;
                    }
                    const auto data = mPrivate.read_file(path);
                    result = data ? mLive.write_file_atomic(path, *data) : core::status(data.get_error());
                };
                if (!mMetas.empty() && (!mControl.next(cook_part::METADATA, 0, mMetas.size()) ||
                    !mControl.perform(mMetas.size(), save))) {
                    return core::error(core::error_code::CANCELLED, "stopped saving asset metadata");
                }
                return result;
            }
    };
}

struct cook_snapshot::state {
    cook_control control = {};
    importer_registry *live = nullptr;
    importer_registry importers = {};
    asset_type_registry types = {};
    std::map<core::vfs::file_system *, std::unique_ptr<cook_files>> layers = {};
    std::unique_ptr<asset_database> copy = {};
};

cook_snapshot::cook_snapshot(asset_database &live, cook_control control) :
    mState(std::make_unique<state>()) {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "capture the registries before dispatch");
    auto &view = *mState;
    view.control = std::move(control);
    view.live = live.mImporters;
    ++view.live->mExportReaders;
    view.importers.mView = live.mImporters->mView;
    for (const auto *type : live.types().types()) {
        asset_type_desc item = {};
        item.id = type->id;
        item.name = type->name;
        item.version = type->version;
        item.flags = type->flags;
        item.exportInspector = type->exportInspector;
        const auto registered = view.types.register_type(std::move(item));
        CONJURE_ASSERT(registered.has_value(), "a registered type is valid");
        (void) registered;
    }
    const auto layer = [&](core::vfs::file_system *files) {
        auto &held = view.layers[files];
        if (!held) {
            held = std::make_unique<cook_files>(*files, view.control, files == live.mFileSystem ? live.mCacheRoot : "");
        }
        return held.get();
    };
    view.copy = std::make_unique<asset_database>(*layer(live.mFileSystem), view.importers, view.types, live.mJobs);
    asset_database &copy = *view.copy;
    copy.mCook = &view.control;
    copy.mMounts = live.mMounts;
    for (auto &mount : copy.mMounts) {
        mount.fileSystem = layer(mount.fileSystem);
    }
    copy.mPlatform = live.mPlatform;
    copy.mCacheRoot = live.mCacheRoot;
    copy.mCache = std::make_unique<asset_cache>(copy.vfs(), copy.mCacheRoot, copy.mPlatform);
    copy.mEntries = live.mEntries;
    copy.mTaken = live.mTaken;
    copy.mLeftOut = live.mLeftOut;
    copy.mNewLinkedMetas = live.mNewLinkedMetas;
    copy.mCheckFolderRemovals = false;
    copy.mSnapshotHolds = 1;
}

cook_snapshot::~cook_snapshot() {
    auto *live = mState->live;
    mState.reset();
    --live->mExportReaders;
}

asset_database &cook_snapshot::database() {
    return *mState->copy;
}

core::result<scan_report> cook_snapshot::scan() {
    auto &copy = database();
    CONJURE_TRY_ASSIGN(auto report, copy.scan_sources());
    // On the unchanged fast path the scan reused this digest without reading the source. A combined
    // digest with side files is not a source digest. Those files were hashed individually on read.
    for (const auto &entry : copy.mEntries) {
        const auto &record = entry.record;
        if (!record.is_sub_asset() && record.sourceHash != 0 && entry.sideFiles.empty() &&
            record.status != asset_record_status::MISSING_SOURCE) {
            auto &layer = static_cast<cook_files &>(copy.file_system_of(record.mountIndex));
            layer.remember_hash(copy.file_path_for(record.mountIndex, record.relativePath), record.sourceHash);
        }
    }
    for (auto &entry : mState->layers) {
        entry.second->seal();
    }
    return report;
}

core::status cook_snapshot::publish_metadata() {
    for (auto &entry : mState->layers) {
        CONJURE_TRY(entry.second->publish());
    }
    return core::status::success();
}

std::string cook_snapshot::changed_input() const {
    for (const auto &entry : mState->layers) {
        const auto &path = entry.second->changed();
        if (path.empty()) {
            continue;
        }
        std::string source = path;
        if (entry.second->in_cache(path)) {
            // Only pay for the reverse lookup on failure. A sub-asset shares its primary's source.
            const auto &copy = *mState->copy;
            for (const auto &item : copy.mEntries) {
                if (copy.cache()->blob_path(item.record.id) == path) {
                    source = copy.file_path_for(item.record.mountIndex, item.record.relativePath);
                    break;
                }
            }
        }
        return std::format("'{}' changed while the game was exported. Export again to include the change.", source);
    }
    return {};
}
