#include "conjure/testing/doctest.h"
#include "conjure/testing/log_capture.h"
#include "conjure/testing/test_environment.h"
#include "assets_test_support.h"

#include "conjure/assets/asset_cache.h"
#include "conjure/assets/asset_database.h"
#include "conjure/assets/asset_manager.h"
#include "conjure/assets/asset_meta.h"
#include "conjure/assets/asset_source.h"
#include "conjure/assets/file_watcher.h"
#include "conjure/assets/hot_reload.h"
#include "conjure/core/jobs/job_system.h"
#include "conjure/core/vfs/memory_file_system.h"
#include "conjure/core/vfs/path_utils.h"

#include <algorithm>
#include <cstddef>
#include <format>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// Random sequences of what people and their tools do to a project's files, with the editor open or between two
// runs of it: sources are saved, renamed, moved, copied with and without their .meta, deleted and brought back,
// and whole folders are renamed, copied, deleted and brought back, one or two operations before anything looks
// at the files. After every step the database has to hold a few truths, whatever the order was:
//
//   1. A file that is the asset of its uuid and is on disk with its .meta has that uuid.
//   2. A file that is left out as a copy has no record in service.
//   3. A uuid in service is at a file that carries it, and no asset is missing while its file is there.
//   4. Once the files are left alone, further updates see no change and import nothing.
//   5. What is cached for an asset is what its file holds now.
//
// The case keeps its own picture of the files and of who the asset of each uuid is. Where the design leaves
// that open, the picture takes the engine's answer at the next check, and holds the engine to it from then on:
//   - The asset's file was away when the editor started or a project was exported, and a file with its uuid is
//     there that no scan had left out as a copy. That looks like the asset, moved. (A copy that is known for one
//     only stands in: the asset has the uuid back when it returns to its path, however many starts lie between.)
//   - The asset's file came back to another path than it had, while a copy had its uuid. Nothing tells it from
//     one more copy then.
//   - A file with the uuid arrived while the asset's file was away, and it is not the copy that had taken the
//     uuid. That looks like the asset moved (a copy made and the original deleted is how a move across drives
//     arrives), so the file may keep the uuid when the first file returns.
//   - A copy that has the uuid was saved after a scan had seen it with the uuid. The next scan makes it the asset
//     for good, unless the asset's file is back by then.
//   - Once a copy has become the asset for good: it moved, and another file with the uuid is asked before it; or
//     a file came back to a path that had the uuid before, which may be remembered.
// While the asset's file is away, a uuid without a file in service is accepted although a copy is there: a copy
// waits for the next start when the editor saw nothing go. Unit cases say when it does.
// What the operations never do, because the result is a known limit and not a fault:
//   - Put a file at a path that another file had, or has kept for its return, or that an asset had until this pass
//     (a file moved onto a path that has a record). A file with the uuid at the asset's path is the asset,
//     whatever was there before.
//   - Give a copy a path that the scan's claim order asks before the path of the asset it was copied from
//     (shorter, or as long and sorting first). File managers give copies longer names ("x - Copy").
//   - Move a source without its .meta, or damage a .meta.
// A sequence that fails prints its seed, every step it took and the files as the case knows them.

using namespace conjure;
using namespace conjure::assets;
using namespace conjure::assets::testing;

namespace {
    constexpr u32 MAX_UPDATES_TO_SETTLE = 10;
    constexpr u32 QUIET_UPDATES = 2;
    constexpr u32 MAX_DRAWS = 24;
    constexpr usize NOT_A_FILE = static_cast<usize>(-1);

    /// <summary>
    /// SplitMix64: a seed gives the same sequence on every platform and standard library.
    /// </summary>
    class sequence_random final {
        private:
            u64 mState = 0;

        public:
            explicit sequence_random(u64 seed) :
                mState(seed) {}

        public:
            [[nodiscard]] u64 next() noexcept {
                mState += 0x9E3779B97F4A7C15ULL;
                u64 mixed = mState;
                mixed = (mixed ^ (mixed >> 30)) * 0xBF58476D1CE4E5B9ULL;
                mixed = (mixed ^ (mixed >> 27)) * 0x94D049BB133111EBULL;
                return mixed ^ (mixed >> 31);
            }

            [[nodiscard]] u32 below(u32 bound) noexcept {
                return static_cast<u32>(next() % bound);
            }

            [[nodiscard]] bool chance(u32 percent) noexcept {
                return below(100) < percent;
            }
    };

    /// <summary>
    /// A source file as the case knows it.
    /// </summary>
    struct model_file {
        std::string path = {};        // under assets/; while it is deleted, the path it returns to
        std::string text = {};        // what the file holds
        asset_id uuid = {};           // what its .meta carries; null until the engine has written one
        bool hasMeta = false;         // a .meta lies beside it
        std::string trashPath = {};   // where it is kept while deleted; empty while it is in the project
        u32 trashGroup = 0;           // the files one folder delete took share a group
        std::string leftOutAt = {};   // where a scan left it out as a copy; empty when none did
    };

    /// <summary>
    /// A uuid as the case knows it.
    /// </summary>
    struct model_uuid {
        asset_id uuid = {};
        usize owner = NOT_A_FILE;    // the file that is the asset
        usize holder = NOT_A_FILE;   // the file the engine had the uuid at when the truths were last checked
        std::string path = {};       // where the owner was when it last had the uuid
        std::string recordAt = {};   // where the uuid was in service when the truths were last checked
        bool open = false;           // who the asset is is left to the engine until the next check
        bool adopted = false;        // the owner is one the engine chose, not the file the uuid was made for
        std::vector<std::string> heldAt = {};   // every path the uuid was in service at
        std::string standInText = {};           // what a copy that has the uuid held after the last scan; empty = none
    };

    struct sequence_model {
        std::vector<model_file> files = {};
        std::vector<model_uuid> uuids = {};
        std::vector<std::string> folders = {};
        u32 nextName = 0;
        u32 nextTrash = 0;
        u32 nextText = 0;
    };

    enum class action_kind : u8 {
        WRITE,           // 'to' is the text
        RENAME,
        COPY,
        REMOVE_FOLDER,   // 'from' is the folder
        MAKE_FOLDER,     // 'from' is the folder
    };

    struct file_action {
        action_kind kind = action_kind::WRITE;
        std::string from = {};
        std::string to = {};
    };

    /// <summary>
    /// One run of the editor over the project's files: what a start builds and a close tears down.
    /// </summary>
    struct editor_session {
        std::unique_ptr<asset_manager> manager = nullptr;
        std::unique_ptr<asset_database> database = nullptr;
        std::unique_ptr<polling_file_watcher> watcher = nullptr;
        std::unique_ptr<hot_reload_controller> controller = nullptr;

        editor_session(
          core::vfs::memory_file_system &files,
          core::jobs::job_system &jobs,
          importer_registry &importers
        ) {
            asset_manager_desc desc = {};
            desc.jobs = &jobs;
            manager = std::make_unique<asset_manager>(std::move(desc));
            register_test_types(manager->types());
            database = std::make_unique<asset_database>(files, importers, manager->types(), &jobs);
            CONJURE_REQUIRE_OK(database->add_mount("assets", "assets"));
            CONJURE_REQUIRE_OK(database->open(".conjure/cache", "test"));
            manager->swap_source(std::make_unique<cache_asset_source>(*database->cache(), *database));
            CONJURE_REQUIRE_OK(database->scan());
            CONJURE_REQUIRE_OK(database->import_stale(jobs));
            watcher = std::make_unique<polling_file_watcher>(files, jobs, 0.0);
            watcher->add_root("assets");
            CONJURE_REQUIRE_OK(watcher->snapshot());
            controller = std::make_unique<hot_reload_controller>(*database, *manager, *watcher, jobs);
        }

        ~editor_session() {
            controller.reset();
            watcher.reset();
            manager->shutdown();
            manager.reset();
            database.reset();
        }

        editor_session(const editor_session &) = delete;
        editor_session &operator=(const editor_session &) = delete;
    };

    [[nodiscard]] std::string file_path(std::string_view path) {
        return "assets/" + std::string(path);
    }

    [[nodiscard]] std::string asset_path(std::string_view path) {
        return "assets://" + std::string(path);
    }

    [[nodiscard]] std::string_view folder_of(std::string_view path) {
        return core::vfs::path_utils::parent(path);
    }

    [[nodiscard]] std::string_view name_of(std::string_view path) {
        return core::vfs::path_utils::filename(path);
    }

    /// <summary>
    /// The scan's claim order: the shorter path, then the path that sorts first.
    /// </summary>
    [[nodiscard]] bool claims_before(std::string_view left, std::string_view right) noexcept {
        return left.size() != right.size() ? left.size() < right.size() : left < right;
    }

    /// <summary>
    /// One sequence: the files, the case's picture of them, and the editor that runs over them.
    /// </summary>
    class project_sequence final {
        private:
            core::vfs::memory_file_system mFiles = {};
            core::jobs::job_system *mJobs = nullptr;
            importer_registry *mImporters = nullptr;
            std::unique_ptr<editor_session> mSession = nullptr;
            sequence_random mRandom;
            u64 mSeed = 0;
            sequence_model mModel = {};
            std::vector<file_action> mActions = {};   // of the operation that is being drawn
            std::vector<usize> mArrivals = {};        // files that came to a new path with their .meta in this pass
            bool mScanned = false;                    // a scan ran since the truths were last checked
            std::vector<std::string> mSteps = {};
            std::string mViolation = {};

        public:
            project_sequence(u64 seed, core::jobs::job_system &jobs, importer_registry &importers) :
                mJobs(&jobs),
                mImporters(&importers),
                mRandom(seed),
                mSeed(seed) {
                CONJURE_REQUIRE_OK(mFiles.create_directories("assets"));
                for (u32 folder = 0; folder < 2; ++folder) {
                    mModel.folders.push_back(fresh_name('d'));
                    CONJURE_REQUIRE_OK(mFiles.create_directories(file_path(mModel.folders.back())));
                }
                for (u32 file = 0; file < 4; ++file) {
                    static_cast<void>(new_file());
                }
                execute();
                start();
                mSteps.push_back("a project of two folders and four sources is opened");
                sync_and_check();
            }

        public:
            /// <summary>
            /// Runs 'steps' steps. False at the first truth that does not hold; describe() then says which.
            /// </summary>
            [[nodiscard]] bool run(u32 steps) {
                for (u32 step = 0; step < steps && mViolation.empty(); ++step) {
                    const bool closed = mRandom.chance(10);
                    if (closed) {
                        mSession.reset();
                    }
                    std::string what = draw();
                    if (mRandom.chance(25)) {
                        what += ", and before anything looks: " + draw();
                    }
                    end_pass();
                    if (closed) {
                        mSteps.push_back("with the editor closed: " + what + "; the editor is started");
                        start();
                    } else {
                        if (mRandom.chance(8)) {
                            what += ", and a project export scans at once";
                            CONJURE_REQUIRE_OK(mSession->database->scan());
                            CONJURE_REQUIRE_OK(mSession->database->import_stale(*mJobs));
                            scanned();
                        }
                        mSteps.push_back(what);
                        settle();
                    }
                    sync_and_check();
                    if (mViolation.empty() && !closed && mRandom.chance(8)) {
                        mSteps.push_back("the editor is closed and started again");
                        mSession.reset();
                        start();
                        sync_and_check();
                    }
                }
                return mViolation.empty();
            }

            [[nodiscard]] std::string describe() const {
                std::string text = std::format("seed {}: {}\n", mSeed, mViolation);
                for (usize index = 0; index < mSteps.size(); ++index) {
                    text += std::format("  {:2}. {}\n", index, mSteps[index]);
                }
                text += "  the files:\n";
                for (usize index = 0; index < mModel.files.size(); ++index) {
                    const model_file &file = mModel.files[index];
                    const model_uuid *entry = find_uuid(file.uuid);
                    text += std::format(
                      "    {}{} [{}]{}{}\n",
                      file.path,
                      file.trashPath.empty() ? "" : " (deleted)",
                      file.uuid,
                      entry != nullptr && entry->owner == index ? " the asset" : " a copy",
                      entry != nullptr && entry->open ? ", left to the engine" : ""
                    );
                }
                return text;
            }

        private:
            /*---------------------------------------------------------------*/
            // The editor

            void start() {
                mSession = std::make_unique<editor_session>(mFiles, *mJobs, *mImporters);
                scanned();
                if (!mSession->database->stale_ids().empty()) {
                    fail("the start left sources that are owed an import");
                }
                for (u32 update = 0; update < QUIET_UPDATES; ++update) {
                    if (!update_is_quiet()) {
                        fail("an update after the start saw a change or imported a source");
                    }
                }
            }

            /// <summary>
            /// A scan has run. Where an asset's file was away and a file with its uuid was there that no scan had
            /// left out, the scan has decided which file is the asset.
            /// </summary>
            void scanned() {
                mScanned = true;
                for (model_uuid &entry : mModel.uuids) {
                    const bool copyHadIt = entry.holder != NOT_A_FILE && entry.holder != entry.owner;
                    if (present(entry.owner) || copyHadIt) {
                        continue;
                    }
                    for (const usize index : present_files()) {
                        const model_file &file = mModel.files[index];
                        entry.open = entry.open || (file.uuid == entry.uuid && file.leftOutAt != file.path);
                    }
                }
            }

            /// <summary>
            /// Two watcher passes and one update, as a frame of the editor has them. True when the update saw no
            /// change and imported nothing.
            /// </summary>
            [[nodiscard]] bool update_is_quiet() {
                CONJURE_REQUIRE_OK(mSession->watcher->scan_now());
                CONJURE_REQUIRE_OK(mSession->watcher->scan_now());
                mSession->controller->update();
                mSession->manager->flush();
                const hot_reload_report &report = mSession->controller->last_report();
                return report.changesSeen == 0 && report.sourcesReimported == 0;
            }

            void settle() {
                u32 quiet = 0;
                for (u32 update = 0; update < MAX_UPDATES_TO_SETTLE && quiet < QUIET_UPDATES; ++update) {
                    quiet = update_is_quiet() ? quiet + 1 : 0;
                }
                if (quiet < QUIET_UPDATES) {
                    fail(std::format("the files were left alone and {} updates found no rest", MAX_UPDATES_TO_SETTLE));
                    return;
                }
                for (u32 update = 0; update < QUIET_UPDATES; ++update) {
                    if (!update_is_quiet()) {
                        fail("an update after the files had come to rest saw a change or imported a source");
                    }
                }
            }

            void fail(std::string what) {
                if (mViolation.empty()) {
                    mViolation = std::move(what);
                }
            }

            /*---------------------------------------------------------------*/
            // The picture

            [[nodiscard]] const model_uuid *find_uuid(const asset_id &uuid) const {
                for (const model_uuid &entry : mModel.uuids) {
                    if (entry.uuid == uuid) {
                        return &entry;
                    }
                }
                return nullptr;
            }

            [[nodiscard]] bool present(usize index) const {
                return mModel.files[index].trashPath.empty();
            }

            [[nodiscard]] std::vector<usize> present_files() const {
                std::vector<usize> found = {};
                for (usize index = 0; index < mModel.files.size(); ++index) {
                    if (present(index)) {
                        found.push_back(index);
                    }
                }
                return found;
            }

            [[nodiscard]] std::vector<usize> files_in(std::string_view folder) const {
                std::vector<usize> found = {};
                for (usize index = 0; index < mModel.files.size(); ++index) {
                    if (present(index) && folder_of(mModel.files[index].path) == folder) {
                        found.push_back(index);
                    }
                }
                return found;
            }

            /// <summary>
            /// True when a file is at 'path' or has kept it for its return, or when an asset had it until this pass.
            /// </summary>
            [[nodiscard]] bool path_taken(std::string_view path) const {
                const auto has_record = [path](const model_uuid &entry) {
                    return entry.recordAt == path;
                };
                if (std::any_of(mModel.uuids.begin(), mModel.uuids.end(), has_record)) {
                    return true;
                }
                return std::any_of(mModel.files.begin(), mModel.files.end(), [path](const model_file &file) {
                    return file.path == path;
                });
            }

            /// <summary>
            /// A name no file or folder has had: 'n' and 'd' for sources and folders, 'c' and 'e' for their copies,
            /// which are longer as a file manager's are.
            /// </summary>
            [[nodiscard]] std::string fresh_name(char style) {
                const u32 number = mModel.nextName++;
                return style == 'c' || style == 'e' ? std::format("{}{:03} - Copy", style, number)
                                                    : std::format("{}{:03}", style, number);
            }

            [[nodiscard]] std::string fresh_text() {
                return std::format("text {}", mModel.nextText++);
            }

            /// <summary>
            /// Of every uuid whose asset is the file it was made for, the asset's path is asked before the paths of
            /// its copies.
            /// </summary>
            [[nodiscard]] bool claim_order_holds() const {
                for (const model_uuid &entry : mModel.uuids) {
                    if (entry.open || entry.adopted) {
                        continue;
                    }
                    const std::string &owner = mModel.files[entry.owner].path;
                    for (usize index = 0; index < mModel.files.size(); ++index) {
                        const model_file &file = mModel.files[index];
                        if (index != entry.owner && file.uuid == entry.uuid && !claims_before(owner, file.path)) {
                            return false;
                        }
                    }
                }
                return true;
            }

            /*---------------------------------------------------------------*/
            // The operations. Each changes the picture and lists what to do to the files; an empty answer means
            // that it does not apply now.

            void write(std::string_view path, std::string_view text) {
                mActions.push_back(file_action{action_kind::WRITE, file_path(path), std::string(text)});
            }

            void rename(const model_file &file, std::string from, std::string to) {
                if (file.hasMeta) {
                    mActions.push_back(file_action{action_kind::RENAME, meta_path_of(from), meta_path_of(to)});
                }
                mActions.push_back(file_action{action_kind::RENAME, std::move(from), std::move(to)});
            }

            void arrived(usize index) {
                if (mModel.files[index].hasMeta) {
                    mArrivals.push_back(index);
                }
            }

            [[nodiscard]] std::string new_file() {
                const std::string &folder = mModel.folders[mRandom.below(static_cast<u32>(mModel.folders.size()))];
                model_file file = {};
                file.path = folder + "/" + fresh_name('n') + ".ta";
                file.text = fresh_text();
                write(file.path, file.text);
                mModel.files.push_back(file);
                return std::format("a new source {}", file.path);
            }

            [[nodiscard]] std::string edit_file(usize index) {
                model_file &file = mModel.files[index];
                file.text = fresh_text();
                write(file.path, file.text);
                return std::format("{} is saved with other text", file.path);
            }

            [[nodiscard]] std::string move_file(usize index, bool toAnotherFolder) {
                model_file &file = mModel.files[index];
                std::string target = {};
                if (toAnotherFolder) {
                    const std::string &folder = mModel.folders[mRandom.below(static_cast<u32>(mModel.folders.size()))];
                    target = folder + "/" + std::string(name_of(file.path));
                } else {
                    target = std::string(folder_of(file.path)) + "/" + fresh_name(name_of(file.path)[0]) + ".ta";
                }
                if (path_taken(target)) {
                    return {};
                }
                const std::string from = file.path;
                rename(file, file_path(from), file_path(target));
                file.path = target;
                arrived(index);
                return std::format("{} is {} {}", from, toAnotherFolder ? "moved to" : "renamed to", target);
            }

            [[nodiscard]] std::string copy_file(usize index, bool withMeta) {
                const model_file source = mModel.files[index];
                model_file copy = {};
                copy.path = std::string(folder_of(source.path)) + "/" + fresh_name(withMeta ? 'c' : 'n') + ".ta";
                copy.text = source.text;
                mActions.push_back(file_action{action_kind::COPY, file_path(source.path), file_path(copy.path)});
                if (withMeta && source.hasMeta) {
                    copy.uuid = source.uuid;
                    copy.hasMeta = true;
                    std::string from = meta_path_of(file_path(source.path));
                    mActions.push_back(
                      file_action{action_kind::COPY, std::move(from), meta_path_of(file_path(copy.path))}
                    );
                }
                mModel.files.push_back(copy);
                arrived(mModel.files.size() - 1);
                return std::format(
                  "{} is copied to {} {} its .meta",
                  source.path,
                  copy.path,
                  copy.hasMeta ? "with" : "without"
                );
            }

            void trash(usize index, u32 group) {
                model_file &file = mModel.files[index];
                file.trashPath = std::format("trash/{}/{}", mModel.nextTrash++, name_of(file.path));
                file.trashGroup = group;
                rename(file, file_path(file.path), file.trashPath);
            }

            void restore(usize index) {
                model_file &file = mModel.files[index];
                const std::string folder = std::string(folder_of(file.path));
                if (std::find(mModel.folders.begin(), mModel.folders.end(), folder) == mModel.folders.end()) {
                    mModel.folders.push_back(folder);
                }
                rename(file, file.trashPath, file_path(file.path));
                file.trashPath.clear();
                file.trashGroup = 0;
                arrived(index);
            }

            [[nodiscard]] std::string restore_one() {
                std::vector<usize> deleted = {};
                for (usize index = 0; index < mModel.files.size(); ++index) {
                    if (!present(index)) {
                        deleted.push_back(index);
                    }
                }
                if (deleted.empty()) {
                    return {};
                }
                const usize index = deleted[mRandom.below(static_cast<u32>(deleted.size()))];
                restore(index);
                return std::format("{} is brought back", mModel.files[index].path);
            }

            [[nodiscard]] std::string rename_folder(usize folderIndex) {
                const std::string from = mModel.folders[folderIndex];
                const std::string to = fresh_name(from[0]);
                for (const usize index : files_in(from)) {
                    model_file &file = mModel.files[index];
                    file.path = to + "/" + std::string(name_of(file.path));
                    arrived(index);
                }
                mModel.folders[folderIndex] = to;
                mActions.push_back(file_action{action_kind::RENAME, file_path(from), file_path(to)});
                return std::format("the folder {} is renamed to {}", from, to);
            }

            [[nodiscard]] std::string copy_folder(usize folderIndex) {
                const std::string from = mModel.folders[folderIndex];
                const std::string to = fresh_name('e');
                mModel.folders.push_back(to);
                mActions.push_back(file_action{action_kind::MAKE_FOLDER, file_path(to), {}});
                for (const usize index : files_in(from)) {
                    const model_file source = mModel.files[index];
                    model_file copy = source;
                    copy.path = to + "/" + std::string(name_of(source.path));
                    mActions.push_back(file_action{action_kind::COPY, file_path(source.path), file_path(copy.path)});
                    if (source.hasMeta) {
                        mActions.push_back(
                          file_action{
                            action_kind::COPY,
                            meta_path_of(file_path(source.path)),
                            meta_path_of(file_path(copy.path))
                          }
                        );
                    }
                    mModel.files.push_back(copy);
                    arrived(mModel.files.size() - 1);
                }
                return std::format("the folder {} is copied to {}", from, to);
            }

            [[nodiscard]] std::string trash_folder(usize folderIndex) {
                const std::string folder = mModel.folders[folderIndex];
                if (mModel.folders.size() < 2) {
                    return {};
                }
                const u32 group = mModel.nextTrash + 1;
                for (const usize index : files_in(folder)) {
                    trash(index, group);
                }
                mModel.folders.erase(mModel.folders.begin() + static_cast<std::ptrdiff_t>(folderIndex));
                mActions.push_back(file_action{action_kind::REMOVE_FOLDER, file_path(folder), {}});
                return std::format("the folder {} is deleted", folder);
            }

            [[nodiscard]] std::string restore_folder() {
                std::vector<u32> groups = {};
                for (const model_file &file : mModel.files) {
                    const bool known = std::find(groups.begin(), groups.end(), file.trashGroup) != groups.end();
                    if (file.trashGroup != 0 && !known) {
                        groups.push_back(file.trashGroup);
                    }
                }
                if (groups.empty()) {
                    return {};
                }
                const u32 group = groups[mRandom.below(static_cast<u32>(groups.size()))];
                std::string folder = {};
                for (usize index = 0; index < mModel.files.size(); ++index) {
                    if (mModel.files[index].trashGroup == group) {
                        folder = std::string(folder_of(mModel.files[index].path));
                        restore(index);
                    }
                }
                return std::format("the deleted folder {} is brought back", folder);
            }

            [[nodiscard]] std::string operation(u32 pick) {
                const std::vector<usize> files = present_files();
                const usize file = files.empty() ? NOT_A_FILE : files[mRandom.below(static_cast<u32>(files.size()))];
                const usize folder = mRandom.below(static_cast<u32>(mModel.folders.size()));
                if (pick < 8) {
                    return new_file();
                }
                if (pick >= 68) {
                    if (pick < 78) {
                        return restore_one();
                    }
                    if (pick < 85) {
                        return rename_folder(folder);
                    }
                    if (pick < 90) {
                        return copy_folder(folder);
                    }
                    return pick < 95 ? trash_folder(folder) : restore_folder();
                }
                if (file == NOT_A_FILE) {
                    return {};
                }
                if (pick < 22) {
                    return edit_file(file);
                }
                if (pick < 34) {
                    return move_file(file, false);
                }
                if (pick < 44) {
                    return move_file(file, true);
                }
                if (pick < 56) {
                    return copy_file(file, true);
                }
                if (pick < 60) {
                    return copy_file(file, false);
                }
                trash(file, 0);
                return std::format("{} is deleted", mModel.files[file].path);
            }

            /// <summary>
            /// Draws one operation that applies and keeps the claim order, and does it to the files.
            /// </summary>
            [[nodiscard]] std::string draw() {
                for (u32 attempt = 0; attempt < MAX_DRAWS; ++attempt) {
                    const sequence_model before = mModel;
                    const usize arrivals = mArrivals.size();
                    std::string what = operation(mRandom.below(100));
                    if (!what.empty() && claim_order_holds()) {
                        execute();
                        return what;
                    }
                    mModel = before;
                    mArrivals.resize(arrivals);
                    mActions.clear();
                }
                std::string what = new_file();
                execute();
                return what;
            }

            void execute() {
                for (const file_action &action : mActions) {
                    switch (action.kind) {
                        case action_kind::WRITE:
                            CONJURE_REQUIRE_OK(mFiles.create_directories(folder_of(action.from)));
                            CONJURE_REQUIRE_OK(mFiles.write_file(action.from, bytes_of(action.to)));
                            break;
                        case action_kind::RENAME: {
                            const std::string_view folder = folder_of(action.to);
                            CONJURE_REQUIRE_OK(mFiles.create_directories(folder));
                            CONJURE_REQUIRE_OK(mFiles.rename(action.from, action.to));
                            break;
                        }
                        case action_kind::COPY: {
                            const core::result<std::vector<std::byte>> bytes = mFiles.read_file(action.from);
                            CONJURE_REQUIRE_OK(bytes);
                            CONJURE_REQUIRE_OK(mFiles.create_directories(folder_of(action.to)));
                            CONJURE_REQUIRE_OK(mFiles.write_file(action.to, bytes.value()));
                            break;
                        }
                        case action_kind::REMOVE_FOLDER:
                            CONJURE_REQUIRE_OK(mFiles.remove_all(action.from));
                            break;
                        case action_kind::MAKE_FOLDER:
                            CONJURE_REQUIRE_OK(mFiles.create_directories(action.from));
                            break;
                    }
                }
                mActions.clear();
            }

            /// <summary>
            /// The end of one pass of operations. A file that carries a uuid arrived while the asset of that uuid
            /// is away, and it is not the file that had the uuid: the engine may take it for the asset, moved. Or
            /// the asset itself arrived at another path than it had, while a copy had its uuid. An asset the engine
            /// chose has files beside it that were the asset before, or that are asked before it.
            /// </summary>
            void end_pass() {
                for (model_uuid &entry : mModel.uuids) {
                    if (entry.adopted) {
                        const std::string &owner = mModel.files[entry.owner].path;
                        for (const usize index : present_files()) {
                            const model_file &file = mModel.files[index];
                            if (index == entry.owner || file.uuid != entry.uuid) {
                                continue;
                            }
                            const bool arrivedNow = std::find(mArrivals.begin(), mArrivals.end(), index) !=
                              mArrivals.end();
                            const bool hadIt = std::find(entry.heldAt.begin(), entry.heldAt.end(), file.path) !=
                              entry.heldAt.end();
                            entry.open = entry.open || (arrivedNow && hadIt) ||
                              (owner != entry.path && claims_before(file.path, owner));
                        }
                    }
                    if (present(entry.owner)) {
                        const bool copyHadIt = entry.holder != NOT_A_FILE && entry.holder != entry.owner;
                        entry.open = entry.open || (copyHadIt && mModel.files[entry.owner].path != entry.path);
                        continue;
                    }
                    for (const usize index : mArrivals) {
                        entry.open = entry.open || (mModel.files[index].uuid == entry.uuid && index != entry.holder);
                    }
                }
                mArrivals.clear();
            }

            /*---------------------------------------------------------------*/
            // The truths

            void sync_and_check() {
                if (!mViolation.empty()) {
                    return;
                }
                // What the engine wrote: a .meta for every source that had none.
                for (usize index = 0; index < mModel.files.size(); ++index) {
                    model_file &file = mModel.files[index];
                    if (!present(index)) {
                        continue;
                    }
                    const core::result<asset_meta> meta = read_asset_meta(mFiles, meta_path_of(file_path(file.path)));
                    if (!meta.has_value()) {
                        return fail(std::format("{} has no .meta that can be read", file.path));
                    }
                    if (!file.hasMeta) {
                        if (find_uuid(meta.value().id) != nullptr) {
                            return fail(std::format("{} was given a uuid that another file has", file.path));
                        }
                        file.uuid = meta.value().id;
                        file.hasMeta = true;
                        mModel.uuids.push_back(
                          model_uuid{file.uuid, index, NOT_A_FILE, file.path, {}, false, false, {}, {}}
                        );
                    } else if (meta.value().id != file.uuid) {
                        return fail(std::format("the uuid in the .meta of {} was changed", file.path));
                    }
                }
                check_uuids();
                mScanned = false;
                check_files();
                check_records();
            }

            void check_uuids() {
                asset_database &database = *mSession->database;
                for (model_uuid &entry : mModel.uuids) {
                    const std::optional<std::string> at = database.asset_path_of(entry.uuid);
                    const std::optional<asset_record_status> status = database.status_of(entry.uuid);
                    const bool inService = status.has_value() && *status != asset_record_status::MISSING_SOURCE;
                    usize holder = NOT_A_FILE;
                    bool carried = false;
                    for (usize index = 0; index < mModel.files.size(); ++index) {
                        const model_file &file = mModel.files[index];
                        if (present(index) && file.uuid == entry.uuid) {
                            carried = true;
                            if (at.has_value() && *at == asset_path(file.path)) {
                                holder = index;
                            }
                        }
                    }
                    entry.holder = inService ? holder : NOT_A_FILE;
                    if (entry.open && entry.holder != NOT_A_FILE) {
                        entry.adopted = entry.adopted || entry.holder != entry.owner;
                        entry.owner = entry.holder;   // the engine's answer: the truths are asked of this file now
                        entry.open = false;
                    }
                    if (entry.holder == entry.owner) {
                        entry.path = mModel.files[entry.owner].path;
                        entry.standInText.clear();
                    } else if (entry.holder != NOT_A_FILE && mScanned) {
                        const std::string &text = mModel.files[entry.holder].text;
                        if (!entry.standInText.empty() && entry.standInText != text) {
                            entry.adopted = true;
                            entry.owner = entry.holder;   // people went on working on the copy
                            entry.path = mModel.files[entry.owner].path;
                        }
                        entry.standInText = text;
                    }
                    entry.recordAt = entry.holder != NOT_A_FILE ? mModel.files[entry.holder].path : std::string();
                    if (entry.holder != NOT_A_FILE) {
                        const std::string &path = mModel.files[entry.holder].path;
                        if (std::find(entry.heldAt.begin(), entry.heldAt.end(), path) == entry.heldAt.end()) {
                            entry.heldAt.push_back(path);
                        }
                    }
                    const std::string where = at.has_value() ? *at : std::string("nowhere");
                    const std::string_view how = status.has_value() ? to_string(*status) : std::string_view("unknown");
                    if (!at.has_value() && carried) {
                        return fail(std::format("uuid {} has no record although a file carries it", entry.uuid));
                    }
                    if (!at.has_value()) {
                        continue;
                    }
                    if (!entry.open && present(entry.owner)) {
                        if (!inService || holder != entry.owner || *status != asset_record_status::OK) {
                            return fail(
                              std::format(
                                "truth 1: {} is on disk with its .meta, and its uuid {} is {} at {}",
                                mModel.files[entry.owner].path,
                                entry.uuid,
                                how,
                                where
                              )
                            );
                        }
                    } else if (inService && holder == NOT_A_FILE) {
                        return fail(
                          std::format("truth 3: uuid {} is {} at {}, where no file carries it", entry.uuid, how, where)
                        );
                    } else if (!inService && holder != NOT_A_FILE) {
                        return fail(
                          std::format("truth 3: asset {} is missing while its file {} is there", entry.uuid, where)
                        );
                    }
                    if (entry.holder == NOT_A_FILE) {
                        continue;
                    }
                    const core::result<cooked_blob> cached = database.cache()->read(entry.uuid);
                    const std::string payload =
                      cached.has_value() ? text_of(cached.value().payload) : std::string("nothing");
                    if (payload != mModel.files[holder].text) {
                        return fail(
                          std::format(
                            "truth 5: {} holds '{}', and what is cached for it is '{}'",
                            mModel.files[holder].path,
                            mModel.files[holder].text,
                            payload
                          )
                        );
                    }
                }
            }

            void check_files() {
                if (!mViolation.empty()) {
                    return;
                }
                asset_database &database = *mSession->database;
                for (usize index = 0; index < mModel.files.size(); ++index) {
                    model_file &file = mModel.files[index];
                    if (!present(index)) {
                        file.leftOutAt.clear();
                        continue;
                    }
                    const model_uuid *entry = find_uuid(file.uuid);
                    const std::optional<asset_id> id = database.find_by_path(asset_path(file.path));
                    const bool leftOut = id.has_value() &&
                      database.status_of(*id) == std::optional(asset_record_status::DUPLICATE_UUID);
                    file.leftOutAt = leftOut ? file.path : std::string();
                    if (entry != nullptr && entry->holder == index) {
                        if (!id.has_value() || *id != file.uuid) {
                            return fail(std::format("{} is the asset, and its path does not answer so", file.path));
                        }
                    } else if (id.has_value() &&
                               database.status_of(*id) != std::optional(asset_record_status::DUPLICATE_UUID)) {
                        return fail(std::format("truth 2: {} is a copy and has a record in service", file.path));
                    }
                }
            }

            void check_records() {
                if (!mViolation.empty()) {
                    return;
                }
                std::vector<std::string> inService = {};
                for (const asset_record &record : mSession->database->records()) {
                    if (record.status == asset_record_status::MISSING_SOURCE ||
                        record.status == asset_record_status::DUPLICATE_UUID) {
                        continue;
                    }
                    const auto there = [this, &record](usize index) {
                        return present(index) && mModel.files[index].path == record.relativePath;
                    };
                    const std::vector<usize> files = present_files();
                    if (std::none_of(files.begin(), files.end(), there)) {
                        return fail(
                          std::format(
                            "truth 3: the record of {} is {} and no file is there",
                            record.relativePath,
                            to_string(record.status)
                          )
                        );
                    }
                    if (std::find(inService.begin(), inService.end(), record.relativePath) != inService.end()) {
                        return fail(std::format("truth 3: two records in service at {}", record.relativePath));
                    }
                    inService.push_back(record.relativePath);
                }
            }
    };

    /// <summary>
    /// Runs the sequences of 'seeds' seeds from 'firstSeed' on, 'steps' steps each, and prints every one that
    /// fails, up to a handful: one fault usually fails many seeds.
    /// </summary>
    void run_sequences(u64 firstSeed, u32 seeds, u32 steps) {
        core::jobs::job_system jobs = {};
        core::jobs::job_system_desc jobsDesc = {};
        jobsDesc.workerCount = 0;   // imports run where they are asked for
        CONJURE_REQUIRE_OK(jobs.start(jobsDesc));
        importer_registry importers = {};
        CONJURE_REQUIRE_OK(importers.register_importer(std::make_unique<test_importer>()));
        u32 failed = 0;
        for (u64 seed = firstSeed; seed < firstSeed + seeds && failed < 5; ++seed) {
            conjure::testing::log_capture logs = {};
            logs.allow_errors();   // an error line is reported with its sequence below
            project_sequence sequence(seed, jobs, importers);
            const bool held = sequence.run(steps);
            const bool quiet = logs.count(core::log_level::ERR) == 0 && logs.count(core::log_level::FATAL) == 0;
            if (!held || !quiet) {
                ++failed;
                std::string report = sequence.describe();
                if (!quiet) {
                    report += "  the engine logged an error:\n";
                    for (const conjure::testing::captured_log_entry &entry : logs.entries()) {
                        if (entry.level == core::log_level::ERR || entry.level == core::log_level::FATAL) {
                            report += "    " + entry.text + "\n";
                        }
                    }
                }
                FAIL_CHECK(report);
            }
        }
        jobs.stop();
    }
}

TEST_SUITE("assets/sequences") {

    TEST_CASE("sequences - random file operations leave every asset its uuid and its content") {
        run_sequences(1, 25, 12);
    }

    TEST_CASE("sequences - long random file operations leave every asset its uuid and its content [slow]") {
        // From another seed every time the run is given one (CONJURE_TEST_SEED, --conjure-seed).
        run_sequences(conjure::testing::environment().seed, 500, 40);
    }
}
