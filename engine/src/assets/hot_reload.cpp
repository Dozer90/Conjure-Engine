#include "conjure/assets/hot_reload.h"
#include "conjure/assets/asset_meta.h"
#include "conjure/assets/log_category.h"
#include "assets/path_filters.h"

#include "conjure/core/assert.h"
#include "conjure/core/containers/flat_hash_map.h"
#include "conjure/core/jobs/main_thread.h"
#include "conjure/core/log.h"
#include "conjure/core/string_utils.h"
#include "conjure/core/vfs/path_utils.h"

#include <algorithm>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace conjure;
using namespace conjure::assets;

namespace {
    constexpr std::string_view META_SUFFIX = ".meta";

    bool is_in_flight(asset_state state) noexcept {
        return state == asset_state::QUEUED || state == asset_state::LOADING || state == asset_state::FINALISING ||
          state == asset_state::RELOADING;
    }

    bool has_ok_record(const asset_database &database, const asset_id &id) {
        return database.status_of(id) == std::optional<asset_record_status>(asset_record_status::OK);
    }

    /// <summary>
    /// The asset at a watched file's path. A copy that a scan left out is none: its record only says that the
    /// file was refused, and the file that is there now is asked again.
    /// </summary>
    std::optional<asset_id> asset_at(const asset_database &database, std::string_view filePath) {
        std::optional<asset_id> found = database.find_by_file_path(filePath);
        if (found.has_value() &&
            database.status_of(*found) == std::optional<asset_record_status>(asset_record_status::DUPLICATE_UUID)) {
            found.reset();
        }
        return found;
    }

    /// <summary>
    /// The source that produces 'id': the parent of a sub-asset, and 'id' itself otherwise (also without a record).
    /// </summary>
    asset_id source_of(const asset_database &database, const asset_id &id) {
        const std::optional<asset_record> record = database.find(id);
        return record.has_value() && record->is_sub_asset() ? record->parentId : id;
    }

    /// <summary>
    /// Design 3.7: a .meta change marks its owner dirty only when the import it describes differs
    /// from the last one (importer or settings) or the import it describes has not run: the record's
    /// blobs are stale, or the record is in a state an import could change. The metas written by a
    /// scan, by add_file and by an import (sub-asset uuids appended) therefore cause no second
    /// import, whether that import succeeded or failed; an inspector write_meta() that changes the
    /// importer or the settings leaves the owner stale (asset_database tracks an importer switch
    /// itself) and re-imports it. 'kind' is what the watcher reported for the meta.
    /// </summary>
    bool meta_needs_import(const asset_database &database, const asset_id &owner, file_change_kind kind) {
        const core::result<asset_meta> meta = database.read_meta(owner);
        if (!meta.has_value()) {
            return true;
        }
        const std::optional<asset_record> record = database.find(owner);
        if (!record.has_value()) {
            return true;
        }
        if (meta.value().importerId != record->importerId) {
            return true;
        }
        if (canonical_settings_hash(meta.value().settings.root()) != record->settingsHash) {
            return true;
        }
        if (record->status == asset_record_status::IMPORT_FAILED && kind == file_change_kind::ADDED) {
            // The meta appeared: the scan or add_file() wrote it when it registered the source, just before the
            // import that failed. Run again, that import fails the same way and says so a second time. A meta
            // that was changed is another matter (below): the import may have been refused for what it said.
            return false;
        }
        if (record->status == asset_record_status::NO_IMPORTER) {
            // Nothing can import it, unless the importer the meta names has been registered since the scan.
            return database.importers().find(meta.value().importerId) != nullptr;
        }
        // A source in a dependency cycle was imported, and that import is how the cycle was found. A meta that
        // appears beside it asks as it would beside any imported source. A meta that was changed asks, as ever.
        const bool imported = record->status == asset_record_status::OK ||
          (record->status == asset_record_status::CYCLIC_DEPENDENCY && kind == file_change_kind::ADDED);
        if (!imported) {
            return true;
        }
        return database.is_stale(owner);
    }

    /// <summary>
    /// The asset path of a file the watcher reported, or empty when no mount of the watched file system holds
    /// it. A mount over another file system (the engine's content) shares no file with the watched one, even
    /// when its root path matches.
    /// </summary>
    std::string asset_path_of(const asset_database &database, std::string_view filePath) {
        for (const asset_mount &mount : database.mounts()) {
            if (mount.fileSystem != &database.vfs()) {
                continue;
            }
            const std::string prefix = mount.rootPath.empty() ? std::string() : mount.rootPath + "/";
            if (core::str::starts_with(filePath, prefix)) {
                return make_asset_path(mount.name, filePath.substr(prefix.size()));
            }
        }
        return std::string();
    }

    /// <summary>
    /// Whether the scan would ask the watched file 'left' before 'right' for the uuids their metas name: a
    /// read-only mount's files, then the mount mounted first, then the shorter path, then the path that sorts
    /// first. A file no mount holds is asked last.
    /// </summary>
    bool claims_before(const asset_database &database, std::string_view left, std::string_view right) {
        struct place {
            u32 rank = 0;
            std::string_view relativePath = {};
        };
        const auto place_of = [&database](std::string_view filePath) {
            const std::span<const asset_mount> mounts = database.mounts();
            for (u32 index = 0; index < mounts.size(); ++index) {
                const asset_mount &mount = mounts[index];
                const std::string prefix = mount.rootPath.empty() ? std::string() : mount.rootPath + "/";
                if (mount.fileSystem == &database.vfs() && core::str::starts_with(filePath, prefix)) {
                    const u32 rank = (mount.readOnly ? 0u : static_cast<u32>(mounts.size())) + index;
                    return place{rank, filePath.substr(prefix.size())};
                }
            }
            return place{2u * static_cast<u32>(mounts.size()), filePath};
        };
        const place first = place_of(left);
        const place second = place_of(right);
        return first.rank != second.rank ? first.rank < second.rank
                                         : detail::claims_before(first.relativePath, second.relativePath);
    }

    /// <summary>
    /// Whether the source at 'filePath' is the file its record was imported from: no import is owed (the record
    /// is OK, has a type and is not stale), and the file has the size and write time the record holds, which is
    /// how a scan decides not to read a source again. The watcher reports the editor's own writes like anyone's,
    /// a moment after the editor imported them itself (a file copied in, an asset replaced), and it reports what
    /// arrived between its first look and the start-up scan. An edit that keeps the size has another write time.
    /// </summary>
    bool is_as_imported(const asset_database &database, const asset_id &owner, std::string_view filePath) {
        const std::optional<asset_record> record = database.find(owner);
        if (!record.has_value() || record->status != asset_record_status::OK) {
            return false;   // an import that failed is tried again when its source is reported
        }
        if (record->type == asset_type_id::INVALID || database.is_stale(owner)) {
            return false;
        }
        const core::result<core::vfs::file_stat> stat = database.vfs().stat(filePath);
        return stat.has_value() && stat.value().isRegular && stat.value().size == record->sourceSize &&
          static_cast<i64>(stat.value().writeTimeNanoseconds) == record->sourceWriteTime;
    }

    /// <summary>
    /// A source add_file() has just registered. One that arrives imported and up to date is a source that was
    /// moved with its meta: its record was re-pointed, and its cached files are what its bytes and settings
    /// give, so it needs no import. A new file has no type yet and is stale.
    /// </summary>
    void note_added(
      const asset_database &database,
      const asset_id &id,
      std::vector<asset_id> &outDirty,
      std::vector<asset_id> &outCurrent
    ) {
        outDirty.push_back(id);
        const std::optional<asset_record> record = database.find(id);
        if (record.has_value() && record->status == asset_record_status::OK &&
            record->type != asset_type_id::INVALID && !database.is_stale(id)) {
            outCurrent.push_back(id);
        }
    }

    /// <summary>
    /// One update can add, restore and remove many sources and then import them, and each of those edits asks
    /// for the database snapshot. While this lives they are collected; its end writes the snapshot once.
    /// </summary>
    class snapshot_hold final {
        private:
            asset_database *mDatabase = nullptr;

        public:
            explicit snapshot_hold(asset_database &database) noexcept :
                mDatabase(&database) {
                mDatabase->hold_snapshot();
            }

            ~snapshot_hold() {
                core::result<void> saved = mDatabase->release_snapshot();
                if (!saved.has_value()) {
                    CONJURE_LOG_WARN(LOG_ASSETS, "{}", saved.get_error().message());
                }
            }

            snapshot_hold(const snapshot_hold &) = delete;
            snapshot_hold &operator=(const snapshot_hold &) = delete;
    };

    /// <summary>
    /// Each source that is found moved asks for the check for dependency cycles, which walks every record.
    /// While this lives the requests are collected; its end runs the check once.
    /// </summary>
    class cycle_check_hold final {
        private:
            asset_database *mDatabase = nullptr;

        public:
            explicit cycle_check_hold(asset_database &database) noexcept :
                mDatabase(&database) {
                mDatabase->hold_cycle_check();
            }

            ~cycle_check_hold() {
                mDatabase->release_cycle_check();
            }

            cycle_check_hold(const cycle_check_hold &) = delete;
            cycle_check_hold &operator=(const cycle_check_hold &) = delete;
    };
}

/*===========================================================================*/
/*===========================================================================*/
// Constructors and destructors

hot_reload_controller::hot_reload_controller(
  asset_database &database,
  asset_manager &manager,
  file_watcher &watcher,
  core::jobs::job_system &jobs
) :
    mDatabase(&database),
    mManager(&manager),
    mWatcher(&watcher),
    mJobs(&jobs) {}

hot_reload_controller::~hot_reload_controller() {}

/*===========================================================================*/
/*===========================================================================*/
// Public methods

void hot_reload_controller::update() {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "hot_reload_controller::update is main-thread only");
    mLastReport = hot_reload_report();

    // Assets that changed while a load was in flight reload now that (or if) they are LOADED.
    reload_deferred();
    // Loads that were in flight when their source came back are tried again if they missed it.
    retry_missed();

    mChanges.clear();
    mReturned.clear();
    mWatcher->poll(mChanges);
    mLastReport.changesSeen = static_cast<u32>(mChanges.size());

    const snapshot_hold snapshotHold(*mDatabase);   // every return below writes the snapshot at most once
    std::vector<asset_id> dirty = {};
    std::vector<asset_id> current = {};   // of dirty: moved with their meta, cached files still good
    collect_dirty(dirty, current);

    // IMPORT_FAILED means the import already ran for the current source state; a change to the
    // source, its meta or a side file puts the owner back into dirty through collect_dirty.
    std::vector<asset_id> cacheMisses = mManager->failed_ids(assets_error::CACHE_MISS);
    const usize missingCount = cacheMisses.size();   // what follows them in the list is there, and damaged
    // A cached file that is there but damaged is rebuilt the same way, once: its repair is spent further down,
    // where its source was imported and its slot is asked again. A slot whose load fails on the file the repair
    // wrote is left alone until it has loaded or its source changes: a disk that keeps returning bad bytes would
    // otherwise run an import on every update. A changed source is imported in this update anyway, and its slot
    // is asked again even when that import writes the payload it wrote before.
    std::erase_if(mRepaired, [this, &dirty](const asset_id &id) {
        const asset_state state = mManager->state_of(id);
        if (state != asset_state::FAILED && !is_in_flight(state)) {
            return true;
        }
        return std::find(dirty.begin(), dirty.end(), source_of(*mDatabase, id)) != dirty.end();
    });
    for (const asset_id &damaged : mManager->failed_ids(assets_error::CACHE_CORRUPT)) {
        if (std::find(mRepaired.begin(), mRepaired.end(), damaged) == mRepaired.end()) {
            cacheMisses.push_back(damaged);
        }
    }
    for (const asset_id &failed : cacheMisses) {
        if (has_ok_record(*mDatabase, failed)) {
            dirty.push_back(failed);
        }
    }
    std::sort(dirty.begin(), dirty.end());
    dirty.erase(std::unique(dirty.begin(), dirty.end()), dirty.end());
    if (dirty.empty()) {
        return;
    }

    // A load whose job was out when its source came back may have read the record while it still said
    // MISSING_SOURCE. It fails with NOT_FOUND after this update, too late for the retry further down, which
    // sees only the slots that have failed already. retry_missed() looks at it again when it has ended. The
    // sub-asset uuids come from the meta, which lists them whether or not their records survived.
    const auto note_in_flight = [this](const asset_id &id) {
        if (is_in_flight(mManager->state_of(id)) && std::find(mRacing.begin(), mRacing.end(), id) == mRacing.end()) {
            mRacing.push_back(id);
        }
    };
    for (const asset_id &owner : mReturned) {
        note_in_flight(owner);
        const core::result<asset_meta> meta = mDatabase->read_meta(owner);
        if (!meta.has_value()) {
            continue;
        }
        for (const sub_asset_entry &sub : meta.value().subAssets) {
            note_in_flight(sub.id);
        }
    }

    // A source that was only moved is not imported: its bytes and settings are what its cached files were made
    // from. It stays in dirty, which wakes the loads that were refused while it was away.
    std::vector<asset_id> stale = dirty;
    std::erase_if(stale, [&current](const asset_id &id) {
        return std::find(current.begin(), current.end(), id) != current.end();
    });
    import_report imported = {};
    if (!stale.empty()) {
        core::result<import_report> result = mDatabase->import(stale, *mJobs);
        if (!result.has_value()) {
            CONJURE_LOG_WARN(LOG_ASSETS, "hot reload import failed: {}", result.get_error().to_string());
            return;
        }
        imported = std::move(result).value();
    }
    mLastReport.sourcesReimported = imported.sourcesImported;

    // Changed blobs plus, for the previously missing or damaged ones, the failed slots themselves, so
    // the repair re-queues them even when the payload hash is unchanged. Only a record that
    // is OK after the import has a blob now; a dropped sub-asset has no record any more.
    std::vector<asset_id> changed = std::move(imported.changed);
    for (usize index = 0; index < cacheMisses.size(); ++index) {
        const asset_id &failed = cacheMisses[index];
        if (!has_ok_record(*mDatabase, failed)) {
            continue;   // its import failed, now or earlier: whoever imports the source next owes the slot its load
        }
        changed.push_back(failed);
        // The one repair of a damaged file: its source was imported in this update, and its slot is asked again
        // below. A source that was only moved was not imported. Its slot reads the damaged file once more and
        // is repaired by the next update.
        const bool importedNow = std::binary_search(stale.begin(), stale.end(), failed) ||
          std::binary_search(stale.begin(), stale.end(), source_of(*mDatabase, failed));
        if (index >= missingCount && importedNow) {
            mRepaired.push_back(failed);
        }
    }
    // A restored source can produce byte-identical blobs. Its previous NOT_FOUND loads still
    // need a retry, including any surviving children. Only an import of their own source can
    // wake them, so an unrelated edit cannot loop on a missing file or a broken importer.
    for (const asset_id &failed : mManager->failed_ids(assets_error::NOT_FOUND)) {
        const std::optional<asset_record> record = mDatabase->find(failed);
        if (!record.has_value() || record->status != asset_record_status::OK) {
            continue;
        }
        const asset_id &owner = record->is_sub_asset() ? record->parentId : record->id;
        if (std::binary_search(dirty.begin(), dirty.end(), owner)) {
            changed.push_back(failed);
        }
    }
    std::sort(changed.begin(), changed.end());
    changed.erase(std::unique(changed.begin(), changed.end()), changed.end());
    if (changed.empty()) {
        return;
    }

    std::vector<asset_id> ordered = {};
    mDatabase->collect_dependents(changed, ordered);
    const asset_type_registry &types = mDatabase->types();
    for (const asset_id &id : ordered) {
        const bool isChanged = std::binary_search(changed.begin(), changed.end(), id);
        const asset_state state = mManager->state_of(id);
        if (state == asset_state::FAILED && isChanged) {
            mManager->retry_failed(id);
            mLastReport.reloaded.push_back(id);
            ++mLastReport.reloads;
            continue;
        }
        if (state == asset_state::UNLOADED && isChanged) {
            static_cast<void>(mManager->refresh_record_type(id));
        }
        if (state != asset_state::LOADED && !is_in_flight(state)) {
            continue;   // UNLOADED or FAILED for another reason: nothing resident to refresh
        }
        bool reload = isChanged;
        if (!reload) {
            const std::optional<asset_type_id> type = mDatabase->type_of(id);
            const asset_type_desc *desc = type.has_value() ? types.find(*type) : nullptr;
            reload = desc != nullptr && has_flag(desc->flags, asset_type_flags::RELOAD_WITH_DEPENDENCIES);
        }
        if (!reload) {
            continue;
        }
        reload_or_defer(id);
    }
}

/*===========================================================================*/
/*===========================================================================*/
// Private methods

void hot_reload_controller::collect_dirty(std::vector<asset_id> &outDirty, std::vector<asset_id> &outCurrent) {
    // Removed sources first, then what changed, and the added sources last. A move or a rename outside the
    // editor arrives as a REMOVED and an ADDED in path order. With the old name marked missing first, the file
    // at the new name is recognised as the asset that moved, whichever name sorts first: a rename that only
    // changes letter case reports the new name first, and on a disk that ignores case the old name still
    // answers, so nothing but this order says that it is gone (code sweep F299).
    //
    // An asset and a leftover copy of it can arrive in one update: their folder was renamed, or both came back
    // with a branch or out of the recycle bin. The first of them that is asked gets the uuid, and the watcher's
    // path order asks "robot - Copy.ta" before "robot.ta". So the added sources are asked in this order:
    // - A file at a path that has a record. It is the asset that was there, back again, and it takes its record
    //   up before a copy can be taken for it.
    // - The others in the scan's claim order (the shorter path first), which is what a start decides for two
    //   files that both could be the asset that moved.
    const auto removes_a_source = [](const file_change &change) {
        return change.kind == file_change_kind::REMOVED && !core::str::ends_with(change.path, META_SUFFIX) &&
          !detail::is_temporary_path(change.path);
    };
    const auto adds_a_source = [this](const file_change &change) {
        return change.kind == file_change_kind::ADDED && !core::str::ends_with(change.path, META_SUFFIX) &&
          !detail::is_temporary_path(change.path) && !mDatabase->is_cache_path(change.path);
    };
    const cycle_check_hold cycleHold(*mDatabase);   // one check for every source this update finds moved
    mMustImport.clear();
    bool removed = false;   // a source or a meta went
    for (const file_change &change : mChanges) {
        if (change.kind == file_change_kind::REMOVED && !detail::is_temporary_path(change.path) &&
            !mDatabase->is_cache_path(change.path)) {
            removed = true;
        }
        if (removes_a_source(change)) {
            std::erase_if(mRefused, [&change](const refused_copy &copy) {
                return copy.filePath == change.path;   // a refused copy that went itself
            });
            collect_change(change, outDirty, outCurrent);
        }
    }
    std::vector<const file_change *> returned = {};   // added at a path that has a record
    std::vector<const file_change *> arrived = {};
    for (const file_change &change : mChanges) {
        if (adds_a_source(change)) {
            (asset_at(*mDatabase, change.path).has_value() ? returned : arrived).push_back(&change);
        } else if (!removes_a_source(change)) {
            collect_change(change, outDirty, outCurrent);
        }
    }
    std::stable_sort(arrived.begin(), arrived.end(), [this](const file_change *left, const file_change *right) {
        return claims_before(*mDatabase, left->path, right->path);
    });
    for (const file_change *change : returned) {
        collect_change(*change, outDirty, outCurrent);
    }
    for (const file_change *change : arrived) {
        collect_change(*change, outDirty, outCurrent);
    }

    // A removal is the reason to ask the refused copies again, and they are asked one watcher pass later. A
    // rename reports a removal too, and it can report its old name one pass before its new one: the file that
    // was really renamed has to be seen before an older copy of the same asset is offered the uuid. Every
    // further removal moves the question on, and it comes after both passes of the update that asks it.
    const u64 pass = mWatcher->pass_count();
    if (removed && !mRefused.empty()) {
        mRetryAtPass = pass + 1;
    } else if (mRetryAtPass != 0 && pass >= mRetryAtPass) {
        mRetryAtPass = 0;
        retry_refused(outDirty, outCurrent);
    }

    // A source that read a file which changed or went is imported, also when it arrived in this update with its
    // cached files in order: its hash was taken with the side files it knew, and on a disk that ignores case
    // those still answer after the folder they are in was given another spelling.
    std::erase_if(outCurrent, [this](const asset_id &id) {
        return std::find(mMustImport.begin(), mMustImport.end(), id) != mMustImport.end();
    });
}

void hot_reload_controller::collect_change(
  const file_change &change,
  std::vector<asset_id> &outDirty,
  std::vector<asset_id> &outCurrent
) {
    std::string_view path = change.path;
    if (detail::is_temporary_path(path)) {
        return;   // an atomic write in progress, never a source
    }
    if (mDatabase->is_cache_path(path)) {
        // The watched root can hold the cache (an assets folder outside the project). An import writes
        // there, so taking those files for sources would make every import the cause of the next.
        return;
    }
    const bool isMeta = core::str::ends_with(path, META_SUFFIX);
    if (isMeta) {
        path.remove_suffix(META_SUFFIX.size());
    }

    // A file that appears where a scan had left out a copy is a file like any other: that copy went, and an
    // asset can have been moved to its path.
    const std::optional<asset_id> owner = change.kind == file_change_kind::ADDED
      ? asset_at(*mDatabase, path)
      : mDatabase->find_by_file_path(path);
    if (owner.has_value()) {
        const bool metaChanged = isMeta && change.kind != file_change_kind::REMOVED;
        if (metaChanged && !meta_needs_import(*mDatabase, *owner, change.kind)) {
            return;
        }
        // A source that is reported and is the file its record was imported from asks for nothing, and nothing
        // came back: its record was in service all along. The sources that read it as a side file are told
        // below all the same, since their imports may be older than the file.
        const bool asImported = !isMeta && change.kind != file_change_kind::REMOVED &&
          is_as_imported(*mDatabase, *owner, path);
        if (change.kind == file_change_kind::REMOVED && !isMeta) {
            // Design 3.7: REMOVED -> MISSING_SOURCE. Loaded payloads stay loaded; a fresh load
            // fails NOT_FOUND until the file comes back or the record is deleted.
            core::result<void> marked = mDatabase->mark_source_missing(*owner);
            if (!marked.has_value()) {
                CONJURE_LOG_WARN(
                  LOG_ASSETS,
                  "hot reload cannot mark '{}' missing: {}",
                  path,
                  marked.get_error().message()
                );
            }
            // Nothing to import for a source that is gone. The sources that read it as a side file are told
            // below, like those of a side file that has no record of its own.
        } else if (!asImported) {
            if (change.kind == file_change_kind::ADDED && !isMeta) {
                // The file is back (moved back or re-created): the record returns to service and
                // is re-imported like any other dirty source.
                core::result<void> restored = mDatabase->mark_source_present(*owner);
                if (restored.has_value()) {
                    mReturned.push_back(*owner);
                } else {
                    CONJURE_LOG_WARN(
                      LOG_ASSETS,
                      "hot reload cannot restore '{}': {}",
                      path,
                      restored.get_error().message()
                    );
                }
            }
            outDirty.push_back(*owner);
        }
    } else if (change.kind == file_change_kind::ADDED && !isMeta) {
        std::string assetPath = asset_path_of(*mDatabase, path);
        if (!assetPath.empty()) {
            core::result<asset_id> added = mDatabase->add_file(assetPath);
            // A file refused for its uuid can be the asset itself, back at the path it had before a copy took
            // the uuid. Then nothing was refused.
            const bool cameBack = !added.has_value() && added.get_error().is(assets_error::DUPLICATE_UUID) &&
              give_back(assetPath, path, outDirty, outCurrent);
            if (added.has_value()) {
                note_added(*mDatabase, added.value(), outDirty, outCurrent);
                mReturned.push_back(added.value());
            } else if (!cameBack && (!added.get_error().is_category<assets_error>() ||
                                     !added.get_error().is(assets_error::NOT_FOUND))) {
                CONJURE_LOG_WARN(
                  LOG_ASSETS,
                  "hot reload cannot add '{}': {}",
                  assetPath,
                  added.get_error().message()
                );
                if (added.get_error().is(assets_error::DUPLICATE_UUID)) {
                    remember_refused(std::move(assetPath), path);   // asked again after a removal
                }
            }
        }
    }

    // A side file belongs to every source that read it. A mount over another file system (the engine's
    // content) shares no file with the watched one, even when its root path matches.
    for (u32 mountIndex = 0; mountIndex < mDatabase->mounts().size(); ++mountIndex) {
        const asset_mount &mount = mDatabase->mounts()[mountIndex];
        if (mount.fileSystem != &mDatabase->vfs()) {
            continue;
        }
        const std::string prefix = mount.rootPath.empty() ? std::string() : mount.rootPath + "/";
        if (!core::str::starts_with(path, prefix)) {
            continue;
        }
        const std::string sideAssetPath = make_asset_path(mount.name, path.substr(prefix.size()));
        for (const asset_id &sideOwner : mDatabase->owners_of_side_file(sideAssetPath)) {
            outDirty.push_back(sideOwner);
            mMustImport.push_back(sideOwner);
        }
    }
}

void hot_reload_controller::remember_refused(std::string assetPath, std::string_view filePath) {
    const auto known = [&assetPath](const refused_copy &copy) {
        return copy.assetPath == assetPath;
    };
    if (std::any_of(mRefused.begin(), mRefused.end(), known)) {
        return;
    }
    const core::result<asset_meta> meta = read_asset_meta(mDatabase->vfs(), meta_path_of(filePath));
    mRefused.push_back(
      refused_copy{std::move(assetPath), std::string(filePath), meta.has_value() ? meta.value().id : asset_id()}
    );
}

void hot_reload_controller::retry_refused(std::vector<asset_id> &outDirty, std::vector<asset_id> &outCurrent) {
    // The copy was made first and the original deleted later: the copy was refused when it appeared, and it is
    // the asset once the original has gone, source and meta. Two things make a copy wait instead.
    // - The asset's meta is still at its path with the uuid. The asset is not gone then: a tool that writes a
    //   file anew deletes it first, and the file that comes back must find its uuid where it left it.
    // - The uuid has no record. The editor itself deleted the asset, and undoing that delete registers the file
    //   again, which needs the uuid free. The copy waits for the next start, where a scan decides.
    // A copy whose own meta no longer carries the uuid it was refused for is asked like a new file. Of two
    // copies the first in the scan's claim order is asked first (the shorter path), as among added sources: the
    // folder of an asset and its copy that was copied whole, and the old folder deleted, leaves two files that
    // both could be the asset.
    std::stable_sort(mRefused.begin(), mRefused.end(), [this](const refused_copy &left, const refused_copy &right) {
        return claims_before(*mDatabase, left.filePath, right.filePath);
    });
    std::vector<refused_copy> stillRefused = {};
    for (refused_copy &copy : mRefused) {
        const core::result<asset_meta> meta = read_asset_meta(mDatabase->vfs(), meta_path_of(copy.filePath));
        const bool sameUuid = !copy.uuid.is_null() && meta.has_value() && meta.value().id == copy.uuid;
        std::string originalPath = {};
        if (sameUuid) {
            std::optional<std::string> owner = mDatabase->asset_path_of(copy.uuid);
            if (!owner.has_value()) {
                stillRefused.push_back(std::move(copy));
                continue;
            }
            if (*owner == copy.assetPath) {
                continue;   // a scan made it the asset meanwhile
            }
            const core::result<asset_meta> original = mDatabase->read_meta(copy.uuid);
            const bool metaGone = !original.has_value() && original.get_error().is(assets_error::NOT_FOUND);
            if (!metaGone && (!original.has_value() || original.value().id == copy.uuid)) {
                stillRefused.push_back(std::move(copy));   // (a meta that cannot be read gives nothing away)
                continue;
            }
            originalPath = std::move(*owner);
        }
        core::result<asset_id> added = mDatabase->add_file(copy.assetPath);
        if (added.has_value()) {
            note_added(*mDatabase, added.value(), outDirty, outCurrent);
            mReturned.push_back(added.value());
            if (sameUuid && added.value() == copy.uuid) {
                mTaken.push_back(taken_uuid{std::move(originalPath), copy.uuid});
            }
        } else if (added.get_error().is(assets_error::DUPLICATE_UUID)) {
            stillRefused.push_back(std::move(copy));
        } else if (!added.get_error().is(assets_error::NOT_FOUND) &&
                   !added.get_error().is(core::error_code::ALREADY_EXISTS)) {
            // Gone too, or registered meanwhile, needs no word. Anything else leaves a file without a record.
            CONJURE_LOG_WARN(
              LOG_ASSETS,
              "hot reload cannot add '{}': {}",
              copy.assetPath,
              added.get_error().message()
            );
        }
    }
    mRefused.swap(stillRefused);
}

bool hot_reload_controller::give_back(
  std::string_view assetPath,
  std::string_view filePath,
  std::vector<asset_id> &outDirty,
  std::vector<asset_id> &outCurrent
) {
    const core::result<asset_meta> meta = read_asset_meta(mDatabase->vfs(), meta_path_of(filePath));
    if (!meta.has_value()) {
        return false;
    }
    const asset_id uuid = meta.value().id;
    const auto taken = std::find_if(mTaken.begin(), mTaken.end(), [assetPath, &uuid](const taken_uuid &item) {
        return item.originalPath == assetPath && item.uuid == uuid;
    });
    // The copy that has the uuid now need not be the one that took it, nor be where it was then: it can have
    // been renamed, or deleted and followed by a second copy.
    const std::optional<std::string> holder = mDatabase->asset_path_of(uuid);
    const std::optional<std::string> holderFile = mDatabase->file_path_of(uuid);
    if (taken == mTaken.end() || !holder.has_value() || !holderFile.has_value()) {
        return false;
    }

    // People switch branches with the editor open: the asset left with its meta, a copy that stayed took the
    // uuid, and now the asset is back. A record follows a file only from a source that is missing, so the
    // copy's is called missing for this one step.
    const core::result<void> released = mDatabase->mark_source_missing(uuid);
    if (!released.has_value()) {
        return false;
    }
    const core::result<asset_id> returned = mDatabase->add_file(assetPath);
    if (!returned.has_value()) {
        const core::result<void> kept = mDatabase->mark_source_present(uuid);   // the copy keeps the uuid
        if (!kept.has_value()) {
            CONJURE_LOG_WARN(
              LOG_ASSETS,
              "hot reload cannot restore '{}': {}",
              *holder,
              kept.get_error().message()
            );
        }
        return false;
    }
    CONJURE_LOG_INFO(
      LOG_ASSETS,
      "{} is back and is asset {} again; its copy {} is left out again",
      assetPath,
      uuid,
      *holder
    );
    note_added(*mDatabase, returned.value(), outDirty, outCurrent);
    // Imported, whatever its cached files say: they were made from the copy, and the record lists the side
    // files the copy read. Hashed with those, a model that came back beside its own would pass for imported
    // and go on showing the copy's.
    mMustImport.push_back(returned.value());
    mReturned.push_back(returned.value());
    mRefused.push_back(refused_copy{*holder, *holderFile, uuid});
    // Copies that took the uuid after this path had lost it have nothing to take back any more. An asset that
    // lost it earlier still has: a copy of it can come back before it does.
    mTaken.erase(
      std::remove_if(taken, mTaken.end(), [&uuid](const taken_uuid &item) { return item.uuid == uuid; }),
      mTaken.end()
    );
    return true;
}

void hot_reload_controller::reload_or_defer(const asset_id &id) {
    const asset_state state = mManager->state_of(id);
    const bool switched = is_in_flight(state) && mManager->refresh_record_type(id);
    if (state == asset_state::LOADED || switched) {
        if (switched) {
            std::erase(mDeferred, id);
        } else {
            mManager->reload(id);
        }
        mLastReport.reloaded.push_back(id);
        ++mLastReport.reloads;
        return;
    }
    if (!is_in_flight(state)) {
        return;
    }
    // The load in flight may have read the blob before the re-import wrote the new one, so the
    // slot is reloaded once more as soon as it is LOADED (recorded once).
    if (std::find(mDeferred.begin(), mDeferred.end(), id) == mDeferred.end()) {
        mDeferred.push_back(id);
    }
    mLastReport.deferred.push_back(id);
}

void hot_reload_controller::reload_deferred() {
    if (mDeferred.empty()) {
        return;
    }
    std::vector<asset_id> stillPending = {};
    for (const asset_id &id : mDeferred) {
        const asset_state state = mManager->state_of(id);
        if (state == asset_state::LOADED) {
            mManager->reload(id);
            mLastReport.reloaded.push_back(id);
            ++mLastReport.reloads;
        } else if (is_in_flight(state)) {
            stillPending.push_back(id);
        } else if (state == asset_state::FAILED && has_ok_record(*mDatabase, id)) {
            // The load that was in flight failed, and it may have read what was cached before the import. What
            // is cached now is newer, and nothing else would try the slot: load() queues only an UNLOADED one.
            // It is tried once, since it leaves the list here.
            mManager->retry_failed(id);
            mLastReport.reloaded.push_back(id);
            ++mLastReport.reloads;
        }
        // UNLOADED: nothing resident is out of date, and the next load() reads the new blob.
    }
    mDeferred.swap(stillPending);
}

void hot_reload_controller::retry_missed() {
    if (mRacing.empty()) {
        return;
    }
    std::vector<asset_id> stillRacing = {};
    for (const asset_id &id : mRacing) {
        const asset_state state = mManager->state_of(id);
        if (is_in_flight(state)) {
            stillRacing.push_back(id);
            continue;
        }
        // The slot leaves the list whatever happens next, so it is tried once: a source that is away again, or
        // that came back broken, is not retried at every update. A load that ended LOADED read the record
        // after the source was back and needs nothing.
        const core::error *error = state == asset_state::FAILED ? mManager->last_error(id) : nullptr;
        if (error != nullptr && error->is(assets_error::NOT_FOUND) && has_ok_record(*mDatabase, id)) {
            mManager->retry_failed(id);
            mLastReport.reloaded.push_back(id);
            ++mLastReport.reloads;
        }
    }
    mRacing.swap(stillRacing);
}
