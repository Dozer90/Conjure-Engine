#include "conjure/assets/asset_cooker.h"
#include "conjure/assets/asset_importer.h"
#include "conjure/assets/asset_meta.h"
#include "conjure/assets/asset_pack.h"
#include "conjure/assets/log_category.h"
#include "assets/dependency_loop.h"

#include "conjure/core/assert.h"
#include "conjure/core/containers/flat_hash_map.h"
#include "conjure/core/jobs/main_thread.h"
#include "conjure/core/log.h"
#include "conjure/core/vfs/path_utils.h"

#include <algorithm>
#include <cstddef>
#include <format>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace conjure;
using namespace conjure::assets;

namespace {
    constexpr std::string_view PACK_FILE = "content.cpak";
    constexpr std::string_view MANIFEST_FILE = "manifest.json";
    constexpr std::string_view ENGINE_MOUNT = "engine";

    /// <summary>
    /// Only records that have (or can get) a blob of their own can be cooked.
    /// </summary>
    bool can_cook(asset_record_status status) noexcept {
        return status == asset_record_status::OK || status == asset_record_status::IMPORT_FAILED;
    }

    /// <summary>
    /// Strays an includeAll cook leaves out with a warning: files no importer handles and sources
    /// deleted from disk. Broken project state (META_INVALID, DUPLICATE_UUID) still fails the cook.
    /// </summary>
    bool is_skippable_stray(asset_record_status status) noexcept {
        return status == asset_record_status::NO_IMPORTER || status == asset_record_status::MISSING_SOURCE;
    }

    /// <summary>
    /// True for a record without a .meta whose file no importer claims by its name: a .DS_Store or a readme in a
    /// folder that takes no .meta (a plugin outside the project). A .meta that is there and broken is no such file.
    /// </summary>
    bool is_foreign_file(const asset_database &database, const asset_record &record) {
        const std::span<const asset_mount> mounts = database.mounts();
        if (record.status != asset_record_status::META_INVALID || record.mountIndex >= mounts.size()) {
            return false;
        }
        const asset_mount &mount = mounts[record.mountIndex];
        const std::string file = core::vfs::path_utils::join(mount.rootPath, record.relativePath);
        return mount.fileSystem != nullptr && database.importers().find_for_path(record.relativePath) == nullptr
          && !mount.fileSystem->exists(meta_path_of(file));
    }

    /// <summary>
    /// True for the file of an importer whose assets no pack holds (asset_importer::never_packed): the one its record
    /// names, or, where the record's .meta names none that is registered or cannot be read, the one its name claims.
    /// </summary>
    bool is_never_packed(const importer_registry &importers, const asset_record &record) noexcept {
        const asset_importer *importer = importers.find(record.importerId);
        if (importer == nullptr) {
            importer = importers.find_for_path(record.relativePath);
        }
        return importer != nullptr && importer->never_packed();
    }

    /// <summary>
    /// Why a sub-asset that is missing while its source is there is not in the pack, and what to do; empty for any
    /// other record.
    /// </summary>
    std::string outdated_meta_text(const asset_database &database, const asset_record &record) {
        if (record.status == asset_record_status::MISSING_SOURCE && record.is_sub_asset()) {
            const std::optional<asset_record> source = database.find(record.parentId);
            if (source.has_value() && can_cook(source->status)) {
                return std::format(
                  "the .meta of '{}' is out of date: it does not list '{}'. Import the file again where its .meta can "
                  "be written, and keep the new .meta with it",
                  record.relativePath,
                  record.subPath
                );
            }
        }
        return {};
    }

    /// <summary>
    /// Why a stray the cook leaves out is not in the pack: nothing needs it, so there is nothing to correct.
    /// </summary>
    std::string stray_text(const asset_database &database, const asset_record &record) {
        const std::string outdated = outdated_meta_text(database, record);
        return outdated.empty() ? std::format("record is {}", to_string(record.status)) : outdated;
    }

    std::string quoted_path(const asset_database &database, const asset_id &id) {
        return std::format("'{}'", database.asset_path_of(id).value_or(id.to_string()));
    }

    /// <summary>
    /// The shortest way from 'id' back to itself through the assets of a dependency cycle; empty when there is none.
    /// </summary>
    std::string cycle_text(const asset_database &database, const asset_id &id) {
        const std::vector<asset_id> loop = detail::shortest_loop(id, [&database](const asset_id &asset) {
            std::vector<asset_id> named = database.dependencies_of(asset);
            std::erase_if(named, [&database](const asset_id &dependency) {
                return database.status_of(dependency) != asset_record_status::CYCLIC_DEPENDENCY;
            });
            return named;
        });
        return detail::loop_text(loop, [&database](const asset_id &asset) {
            return database.asset_path_of(asset).value_or(asset.to_string());
        });
    }

    /// <summary>
    /// True when the file of a missing asset is there and is another asset now: its .meta was lost, or cannot be read.
    /// </summary>
    bool has_new_id(const asset_database &database, const asset_record &record) {
        const asset_id primary = record.is_sub_asset() ? record.parentId : record.id;
        const std::optional<std::string> path = database.asset_path_of(primary);
        const std::optional<asset_id> now = path.has_value() ? database.find_by_path(*path) : std::nullopt;
        return now.has_value() && *now != primary
          && database.status_of(*now) != asset_record_status::MISSING_SOURCE;
    }

    /// <summary>
    /// Why a record the pack needs can never import, and what to do about it. An export shows this to the maker of
    /// the game, who knows no status names.
    /// </summary>
    std::string failure_text(const asset_database &database, const asset_record &record, const scan_report &scan) {
        switch (record.status) {
            case asset_record_status::MISSING_SOURCE: {
                const std::string outdated = outdated_meta_text(database, record);
                if (!outdated.empty()) {
                    return outdated;
                }
                return has_new_id(database, record)
                  ? "its file has another id now, since its .meta was lost or cannot be read: put the old .meta back, "
                    "or choose the file again in what names it"
                  : "its file is gone: put it back, or take it out of what names it";
            }
            case asset_record_status::CYCLIC_DEPENDENCY: {
                const std::string cycle = cycle_text(database, record.id);
                return std::format(
                  "it leads back to itself{}, so it can never load: take one asset of the loop out of the list that "
                  "names it, such as a font's 'fallback'",
                  cycle.empty() ? std::string() : std::format(" ({})", cycle)
                );
            }
            case asset_record_status::NO_IMPORTER:
                return "the engine cannot read this kind of file: take it out of what names it, or save it in a format "
                       "the engine reads";
            case asset_record_status::META_INVALID:
                return "its .meta file is missing or damaged, as the log says: put the right one back, or delete it "
                       "for a new one, whose new id nothing names yet";
            case asset_record_status::DUPLICATE_UUID: {
                for (const auto &[id, warning] : scan.copyWarnings) {
                    if (id == record.id) {
                        return warning;
                    }
                }
                const core::result<asset_meta> meta = database.read_meta(record.id);
                const auto mounts = database.mounts();
                if (record.mountIndex < mounts.size() && mounts[record.mountIndex].name == "modules" &&
                    mounts[record.mountIndex].access_for(record.relativePath) == meta_access::READ_ONLY) {
                    return std::format(
                      "its .meta file has the id of {}. Ask the plugin author for a version with a different id",
                      meta.has_value() ? quoted_path(database, meta.value().id) : std::string("another asset")
                    );
                }
                return std::format(
                  "its .meta file has the id of {}: delete the .meta to give this file an id of its own",
                  meta.has_value() ? quoted_path(database, meta.value().id) : std::string("another asset")
                );
            }
            case asset_record_status::OK:
            case asset_record_status::IMPORT_FAILED:
                break;      // it has or can get a blob (can_cook)
        }
        return std::format("record is {}", to_string(record.status));
    }

    /// <summary>
    /// True when the record's type is registered with COOK_WHEN_REFERENCED: cooked only when reached or named.
    /// </summary>
    bool is_cooked_when_referenced(const asset_type_registry &types, const asset_record &record) noexcept {
        const asset_type_desc *type = types.find(record.type);
        return type != nullptr && has_flag(type->flags, asset_type_flags::COOK_WHEN_REFERENCED);
    }

    /// <summary>
    /// True when the settings ask for the asset by name, as a root or in alwaysInclude.
    /// </summary>
    bool is_named(const cook_settings &settings, const asset_id &id) noexcept {
        const bool isRoot = std::find(settings.roots.begin(), settings.roots.end(), id) != settings.roots.end();
        const bool isAlwaysIncluded =
          std::find(settings.alwaysInclude.begin(), settings.alwaysInclude.end(), id) != settings.alwaysInclude.end();
        return isRoot || isAlwaysIncluded;
    }

    bool is_under_any(std::string_view assetPath, std::span<const std::string> prefixes) noexcept {
        return std::any_of(prefixes.begin(), prefixes.end(), [assetPath](const std::string &prefix) {
            return assetPath.starts_with(prefix);
        });
    }
}

/*===========================================================================*/
/*===========================================================================*/
// Constructors and destructors

asset_cooker::asset_cooker(
  asset_database &database,
  const asset_cache &cache,
  core::vfs::file_system &fileSystem,
  core::jobs::job_system &jobs
) :
    mDatabase(&database),
    mCache(&cache),
    mFileSystem(&fileSystem),
    mJobs(&jobs) {}

asset_cooker::~asset_cooker() {}

/*===========================================================================*/
/*===========================================================================*/
// Public methods

core::result<cook_report> asset_cooker::cook(const cook_settings &settings) {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "asset_cooker::cook is main-thread only");
    mLastReport = cook_report();
    if (settings.outputDirectory.empty()) {
        return core::error(core::error_code::INVALID_ARGUMENT, "cook_settings::outputDirectory is empty");
    }

    core::result<scan_report> scanned = mDatabase->scan();
    if (!scanned.has_value()) {
        return std::move(scanned).get_error();
    }
    return cook_scanned(settings, *scanned);
}

core::result<cook_report> asset_cooker::cook_scanned(
  const cook_settings &settings,
  const scan_report &scanned
) {
    CONJURE_ASSERT(mDatabase->mCook || core::jobs::is_main_thread(), "the live database belongs to main");
    mLastReport = cook_report();
    cook_report &report = mLastReport;
    if (settings.outputDirectory.empty()) {
        return core::error(core::error_code::INVALID_ARGUMENT, "cook_settings::outputDirectory is empty");
    }
    const cook_control inlineControl = {};
    const auto &control = mDatabase->mCook == nullptr ? inlineControl : *mDatabase->mCook;
    const auto stopped = []() {
        return core::error(core::error_code::CANCELLED, "stopped preparing assets");
    };
    // An excluded project copy can change what a scene shows even when the copy itself is outside the pack.
    for (const auto &copy : scanned.copyWarnings) {
        report.warnings.push_back(copy.second);
    }

    // Roots: the requested ones, the always-included ones and built-ins except the starting library, or everything but
    // the strays nothing names, so a stray or deleted file does not block an export of the project. A
    // record of a COOK_WHEN_REFERENCED type is a root in neither case unless the settings name it: it
    // ships only when the content reaches it (docs/design/19_ui_system.md 12.8, D65). Such a record
    // is a candidate root until its type is known. rootPrefixes adds roots by path and skipPrefixes keeps
    // records from being any: the export takes the content of the modules it ships, and of no other. A file whose
    // assets no pack holds (a script) is neither a root nor a stray, whatever its record says.
    const asset_type_registry &types = mDatabase->types();
    std::vector<asset_id> roots = {};
    std::vector<asset_id> candidates = {};
    std::vector<asset_id> prefixCandidates = {};   // the candidates under rootPrefixes
    std::vector<const asset_record *> skippedStrays = {};
    const std::vector<asset_record> records = mDatabase->records();
    const std::span<const asset_mount> mounts = mDatabase->mounts();
    const auto path_of = [mounts](const asset_record &record) {
        return record.mountIndex < mounts.size()
          ? make_asset_path(mounts[record.mountIndex].name, record.relativePath, record.subPath)
          : std::string();
    };
    // The starting library is available in every project. Only a reference or an explicit request should
    // make it part of a game. Test the source path so this includes mesh parts even before the first import.
    const auto startingAsset = [mounts](const asset_record &record) {
        return record.mountIndex < mounts.size() && mounts[record.mountIndex].name == ENGINE_MOUNT &&
          (record.relativePath.starts_with("shapes/") || record.relativePath.starts_with("skies/"));
    };
    usize foundCount = 0;
    if (settings.includeAll) {
        for (const asset_record &record : records) {
            if (!control.next(cook_part::FINDING, foundCount++, records.size())) {
                return stopped();
            }
            const bool named = is_named(settings, record.id);
            const std::string path = path_of(record);
            const bool underRoot = is_under_any(path, settings.rootPrefixes);
            if (!named && !underRoot && (startingAsset(record) || is_under_any(path, settings.skipPrefixes))) {
                continue;
            }
            if (!named && is_never_packed(mDatabase->importers(), record)) {
                continue;
            }
            const bool isStray =
              is_skippable_stray(record.status) || (underRoot && is_foreign_file(*mDatabase, record));
            if (isStray && !named) {
                skippedStrays.push_back(&record);
                continue;
            }
            (named ? roots : candidates).push_back(record.id);
            if (!named && underRoot) {
                prefixCandidates.push_back(record.id);
            }
        }
    } else {
        roots.insert(roots.end(), settings.roots.begin(), settings.roots.end());
        roots.insert(roots.end(), settings.alwaysInclude.begin(), settings.alwaysInclude.end());
        for (const asset_record &record : records) {
            if (!control.next(cook_part::FINDING, foundCount++, records.size())) {
                return stopped();
            }
            if (record.mountIndex < mounts.size() && mounts[record.mountIndex].name == ENGINE_MOUNT &&
                !startingAsset(record)) {
                candidates.push_back(record.id);
                continue;
            }
            if (is_named(settings, record.id) || !is_under_any(path_of(record), settings.rootPrefixes)) {
                continue;
            }
            if (is_never_packed(mDatabase->importers(), record)) {
                continue;
            }
            if (is_skippable_stray(record.status) || is_foreign_file(*mDatabase, record)) {
                skippedStrays.push_back(&record);
                continue;
            }
            candidates.push_back(record.id);
            prefixCandidates.push_back(record.id);
        }
    }

    // A record's type is known once it is imported (a never-imported record is stale), so the stale
    // candidates whose status can cook are imported first: they are the candidates an older cook,
    // with every one a root, imported in its closure loop, so this imports nothing it did not. A
    // record that cannot cook (NO_IMPORTER, MISSING_SOURCE ...) is not imported and keeps its unknown
    // type, so it stays a root and fails as "record is <status>". A candidate whose import fails
    // fails the cook when the final closure reaches it; one left out (its type, known from an
    // earlier import, is COOK_WHEN_REFERENCED) becomes a warning.
    core::flat_hash_set<asset_id> importedThisCook = {};
    std::vector<cook_failure> candidateFailures = {};
    {
        std::vector<asset_id> toImport = {};
        for (const asset_id &id : candidates) {
            const std::optional<asset_record> record = mDatabase->find(id);
            if (!record.has_value()) {
                continue;
            }
            const asset_id primary = record->is_sub_asset() ? record->parentId : id;
            if (mDatabase->is_stale(primary) && can_cook(record->status)) {
                toImport.push_back(primary);
            }
        }
        std::sort(toImport.begin(), toImport.end());
        toImport.erase(std::unique(toImport.begin(), toImport.end()), toImport.end());
        if (!toImport.empty()) {
            for (const asset_id &primary : toImport) {
                importedThisCook.insert(primary);
            }
            core::result<import_report> imported = mDatabase->import_sources(toImport, *mJobs, false);
            if (!imported.has_value()) {
                return std::move(imported).get_error();
            }
            for (const import_failure &failure : imported.value().failures) {
                candidateFailures.push_back(cook_failure{failure.id, failure.assetPath, failure.message});
            }
            report.warnings.insert(
              report.warnings.end(),
              imported.value().warnings.begin(),
              imported.value().warnings.end()
            );
        }
    }
    for (const asset_id &id : candidates) {
        const std::optional<asset_record> record = mDatabase->find(id);
        if (record.has_value() && !is_cooked_when_referenced(types, *record)) {
            roots.push_back(id);
        }
    }
    std::sort(roots.begin(), roots.end());
    roots.erase(std::unique(roots.begin(), roots.end()), roots.end());

    // Dependencies are only known once a source is imported, so the closure and the import of its
    // stale members alternate until no member is left to import. Each primary is imported at most
    // once per cook (importedThisCook), so that part ends. The stable closure then goes to
    // extendRoots, whose new roots start the alternation again; the roots only grow and a root it
    // names again is not new, so the loop ends with the callback. Last, the members' cached files are
    // read (read_members below), and a source whose file cannot be used joins the same import, once.
    // Only the final closure's members can fail as non-cookable.
    std::vector<asset_id> members = {};
    std::vector<cook_failure> memberFailures = {};
    std::vector<asset_id> finalClosure = {};

    // The members' cached files are read once the closure is complete. One that is missing or damaged although
    // its record says it is current (a crash, a partial sync, a disk error) is no different from a stale one:
    // its source is imported, once per cook like every other, and the closure is built again. What still cannot
    // be read after that is the member's failure further down.
    std::vector<core::result<cooked_blob>> blobs = {};   // one per member, in the members' order
    const auto read_members = [&]() -> core::result<std::vector<asset_id>> {
        std::vector<asset_id> damagedSources = {};
        blobs.clear();
        blobs.reserve(members.size());
        for (const asset_id &id : members) {
            if (!control.next(cook_part::READING, blobs.size(), members.size())) {
                return stopped();
            }
            blobs.push_back(mCache->read(id));
            if (blobs.back().has_value()) {
                continue;
            }
            const core::error &error = blobs.back().get_error();
            const bool unusable = error.is(assets_error::CACHE_MISS) || error.is(assets_error::CACHE_CORRUPT);
            const std::optional<asset_record> record = mDatabase->find(id);
            if (!unusable || !record.has_value()) {
                continue;
            }
            const asset_id primary = record->is_sub_asset() ? record->parentId : id;
            if (!importedThisCook.contains(primary)) {
                CONJURE_LOG_WARN(LOG_ASSETS, "cook: importing the source of {} again: {}", id, error.message());
                damagedSources.push_back(primary);
            }
        }
        std::sort(damagedSources.begin(), damagedSources.end());
        damagedSources.erase(std::unique(damagedSources.begin(), damagedSources.end()), damagedSources.end());
        return damagedSources;
    };
    while (true) {
        if (!control.next(cook_part::FINDING, 0, 0)) {
            return stopped();
        }
        core::result<std::vector<asset_id>> closure = mDatabase->dependency_closure(roots);
        if (!closure.has_value()) {
            report.failures.push_back(cook_failure{asset_id(), {}, closure.get_error().to_string()});
            return std::move(closure).get_error();
        }

        // Drop types excluded from packs and records that can never import; the latter are failures.
        members.clear();
        memberFailures.clear();
        std::vector<asset_id> toImport = {};
        for (const asset_id &id : closure.value()) {
            const std::optional<asset_record> record = mDatabase->find(id);
            if (!record.has_value()) {
                memberFailures.push_back(cook_failure{id, {}, "record vanished during cook"});
                continue;
            }
            const asset_type_desc *type = types.find(record->type);
            if (type != nullptr && has_flag(type->flags, asset_type_flags::EXCLUDE_FROM_PACK)) {
                continue;
            }
            if (!can_cook(record->status)) {
                const std::optional<std::string> path = mDatabase->asset_path_of(id);
                memberFailures.push_back(
                  cook_failure{id, path.value_or(std::string()), failure_text(*mDatabase, *record, scanned)}
                );
                continue;
            }
            members.push_back(id);
            const asset_id primary = record->is_sub_asset() ? record->parentId : id;
            if (mDatabase->is_stale(primary) && !importedThisCook.contains(primary)) {
                toImport.push_back(primary);
            }
        }
        std::sort(toImport.begin(), toImport.end());
        toImport.erase(std::unique(toImport.begin(), toImport.end()), toImport.end());
        if (toImport.empty()) {
            if (settings.extendRoots) {
                core::result<std::vector<asset_id>> extra =
                  settings.extendRoots(std::span<const asset_id>(closure.value()));
                if (!extra.has_value()) {
                    report.failures.push_back(cook_failure{asset_id(), {}, extra.get_error().to_string()});
                    return std::move(extra).get_error();
                }
                const usize rootCount = roots.size();
                for (const asset_id &id : extra.value()) {
                    const auto knownEnd = roots.begin() + static_cast<std::ptrdiff_t>(rootCount);
                    if (!std::binary_search(roots.begin(), knownEnd, id)) {
                        roots.push_back(id);
                    }
                }
                if (roots.size() != rootCount) {
                    std::sort(roots.begin(), roots.end());
                    roots.erase(std::unique(roots.begin(), roots.end()), roots.end());
                    continue;
                }
            }
            CONJURE_TRY_ASSIGN(toImport, read_members());
            if (toImport.empty()) {
                finalClosure = std::move(closure).value();
                break;
            }
        }
        for (const asset_id &primary : toImport) {
            importedThisCook.insert(primary);
        }
        core::result<import_report> imported = mDatabase->import_sources(toImport, *mJobs, false);
        if (!imported.has_value()) {
            return std::move(imported).get_error();
        }
        for (const import_failure &failure : imported.value().failures) {
            report.failures.push_back(cook_failure{failure.id, failure.assetPath, failure.message});
        }
        report.warnings.insert(
          report.warnings.end(),
          imported.value().warnings.begin(),
          imported.value().warnings.end()
        );
    }

    // A candidate whose import failed fails the cook only when the final closure reaches it (sorted,
    // as dependency_closure returns it); one nothing reaches is a warning naming it. Import failures
    // are listed ahead of the member failures, so for an asset whose import failed the import message
    // is the one kept by the per-id deduplication below.
    for (cook_failure &failure : candidateFailures) {
        if (std::binary_search(finalClosure.begin(), finalClosure.end(), failure.id)) {
            report.failures.push_back(std::move(failure));
            continue;
        }
        std::string warning = std::format(
          "'{}' not cooked: nothing reaches it and its import failed: {}",
          failure.assetPath,
          failure.message
        );
        report.warnings.push_back(std::move(warning));
    }
    report.failures.insert(report.failures.end(), memberFailures.begin(), memberFailures.end());

    // What rootPrefixes asked for and its type left out: whoever ships the folder expects the file in the pack.
    for (const asset_id &id : prefixCandidates) {
        const std::optional<asset_record> record = mDatabase->find(id);
        const bool reached = std::binary_search(finalClosure.begin(), finalClosure.end(), id);
        const bool failed = std::any_of(candidateFailures.begin(), candidateFailures.end(), [&id](
          const cook_failure &failure
        ) {
            return failure.id == id;
        });
        if (reached || failed || !record.has_value() || !is_cooked_when_referenced(types, *record)) {
            continue;
        }
        std::string warning = std::format(
          "'{}' not cooked: its type ships only when something references it",
          path_of(*record)
        );
        report.warnings.push_back(std::move(warning));
    }

    // A skipped stray that a member depends on is one of those failures, not a warning.
    for (const asset_record *stray : skippedStrays) {
        const bool reached = std::any_of(memberFailures.begin(), memberFailures.end(), [stray](
          const cook_failure &failure
        ) {
            return failure.id == stray->id;
        });
        if (reached) {
            continue;
        }
        const std::optional<std::string> path = mDatabase->asset_path_of(stray->id);
        std::string warning = std::format(
          "'{}' skipped: {}",
          path.value_or(std::string()),
          stray->status == asset_record_status::META_INVALID
            ? std::string("it has no .meta, and no importer reads it")
            : stray_text(*mDatabase, *stray)
        );
        report.warnings.push_back(std::move(warning));
    }

    // Every member must have a valid blob now (they were read above, when the closure was complete); types
    // unregistered since import are failures too. Each member's export inspector reads the blob before it
    // goes into the pack: a refusal is a failure (nothing is written), notices and runtime components go
    // into the report.
    std::vector<asset_export_inspection> inspections(members.size());
    const auto inspect = [&](usize index) {
        if (!blobs[index]) {
            return;
        }
        const auto &blob = *blobs[index];
        const auto *type = types.find(blob.header.type);
        if (type != nullptr && type->exportInspector) {
            const auto path = mDatabase->asset_path_of(members[index]);
            inspections[index] = type->exportInspector(blob, path.value_or(std::string()));
        }
    };
    if (!control.next(cook_part::INSPECTING, 0, members.size()) || !control.perform(members.size(), inspect)) {
        return stopped();
    }
    pack_writer writer = {};
    for (usize index = 0; index < members.size(); ++index) {
        if (!control.next(cook_part::PACKING, index, members.size())) {
            return stopped();
        }
        const asset_id &id = members[index];
        core::result<cooked_blob> &blob = blobs[index];
        const std::optional<std::string> path = mDatabase->asset_path_of(id);
        if (!blob.has_value()) {
            report.failures.push_back(cook_failure{id, path.value_or(std::string()), blob.get_error().to_string()});
            continue;
        }
        if (types.find(blob.value().header.type) == nullptr) {
            report.failures.push_back(cook_failure{id, path.value_or(std::string()), "blob type is not registered"});
            continue;
        }
        const asset_type_desc *type = types.find(blob.value().header.type);
        if (has_flag(type->flags, asset_type_flags::EXCLUDE_FROM_PACK)) {
            continue;
        }
        if (type->exportInspector) {
            asset_export_inspection &inspection = inspections[index];
            for (std::string &notice : inspection.notices) {
                report.notices.push_back(std::move(notice));
            }
            // A handful of components at most, so a linear search. Members are visited in uuid order (the
            // closure is sorted), so the first member that names a component is the lowest one.
            for (std::string &component : inspection.runtimeComponents) {
                const auto known = std::find_if(
                  report.runtimeComponents.begin(),
                  report.runtimeComponents.end(),
                  [&component](const cook_runtime_component &entry) { return entry.component == component; }
                );
                if (known == report.runtimeComponents.end()) {
                    report.runtimeComponents.push_back(
                      cook_runtime_component{std::move(component), id, path.value_or(std::string())}
                    );
                }
            }
            if (!inspection.refusal.empty()) {
                report.failures.push_back(
                  cook_failure{id, path.value_or(std::string()), std::move(inspection.refusal)}
                );
                continue;
            }
        }
        core::result<void> added = writer.add(std::move(blob).value(), path.value_or(std::string()));
        if (!added.has_value()) {
            report.failures.push_back(cook_failure{id, path.value_or(std::string()), added.get_error().to_string()});
        }
    }

    std::sort(report.notices.begin(), report.notices.end());
    report.notices.erase(std::unique(report.notices.begin(), report.notices.end()), report.notices.end());
    std::sort(report.runtimeComponents.begin(), report.runtimeComponents.end(), [](
      const cook_runtime_component &a,
      const cook_runtime_component &b
    ) {
        return a.component < b.component;
    });

    if (!report.failures.empty()) {
        std::stable_sort(report.failures.begin(), report.failures.end(), [](
          const cook_failure &a,
          const cook_failure &b
        ) {
            return a.id < b.id;
        });
        report.failures.erase(
          std::unique(report.failures.begin(), report.failures.end(), [](const cook_failure &a, const cook_failure &b) {
              return a.id == b.id;   // the earliest message of an asset is kept
          }),
          report.failures.end()
        );
        for (const cook_failure &failure : report.failures) {
            CONJURE_LOG_ERROR(LOG_ASSETS, "cook: {} {}: {}", failure.id, failure.assetPath, failure.message);
        }
        return core::make_error(
          assets_error::IMPORT_FAILED,
          std::format("{} asset(s) could not be cooked; nothing was written", report.failures.size())
        );
    }

    const std::string outputDirectory = core::vfs::path_utils::normalize(settings.outputDirectory);
    core::result<void> created = mFileSystem->create_directories(outputDirectory);
    if (!created.has_value()) {
        return core::make_error(
          assets_error::IO_ERROR,
          std::format("cannot create '{}': {}", outputDirectory, created.get_error().message())
        );
    }
    core::result<pack_stats> written = writer.write_in_pieces(
      *mFileSystem,
      core::vfs::path_utils::join(outputDirectory, PACK_FILE),
      [&control](u64 done, u64 total) { return control.next(cook_part::WRITING, done, total); }
    );
    if (!written.has_value()) {
        return std::move(written).get_error();
    }
    if (settings.writeManifest) {
        CONJURE_TRY(writer.write_manifest(*mFileSystem, core::vfs::path_utils::join(outputDirectory, MANIFEST_FILE)));
    }

    report.assetCount = written.value().entryCount;
    report.packBytes = written.value().packBytes;
    report.duplicatesRemoved = written.value().duplicatesRemoved;
    report.contentHash = written.value().contentHash;
    CONJURE_LOG_INFO(
      LOG_ASSETS,
      "cooked {} asset(s) into '{}' ({} bytes, {} duplicate payload(s) removed)",
      report.assetCount,
      outputDirectory,
      report.packBytes,
      report.duplicatesRemoved
    );
    return report;
}
