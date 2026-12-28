#include "editor/ui/panels/asset_folders.h"

#include "editor/ui/ui_common.h"

#include "conjure/editor/editor_context.h"

#include "conjure/core/clock.h"
#include "conjure/core/jobs/job_system.h"
#include "conjure/core/native_path.h"
#include "conjure/core/vfs/native_file_system.h"
#include "conjure/core/vfs/path_utils.h"
#include "conjure/engine/project.h"

#include <algorithm>
#include <atomic>
#include <filesystem>
#include <format>
#include <mutex>
#include <optional>
#include <system_error>
#include <utility>

namespace conjure::editor::ui {

    namespace {
        // How long after a pass began the next may, when nothing in the editor asked for one.
        constexpr f64 FOLDER_PASS_SECONDS = 1.0;

        /// <summary>
        /// Every folder below 'root', sorted; nullopt when the root itself cannot be listed. A folder below it that
        /// cannot be listed is there without what it holds.
        /// </summary>
        [[nodiscard]] std::optional<std::vector<std::string>> folders_below(
          const std::filesystem::path &root,
          std::vector<std::string> &links,
          std::vector<std::string> &withFiles
        ) {
            std::vector<std::string> found = {};
            std::vector<std::pair<std::filesystem::path, std::string>> pending = {{root, std::string()}};
            while (!pending.empty()) {
                const auto [directory, relative] = std::move(pending.back());
                pending.pop_back();
                const core::result<std::vector<core::vfs::native_entry>> listed =
                  core::vfs::list_native_directory(directory);
                if (!listed.has_value()) {
                    if (relative.empty()) {
                        return std::nullopt;
                    }
                    continue;
                }
                bool anyFiles = false;
                for (const core::vfs::native_entry &entry : listed.value()) {
                    const bool linked = entry.kind == core::vfs::native_entry_kind::LINK;
                    std::error_code error = {};
                    if (entry.kind == core::vfs::native_entry_kind::REGULAR_FILE ||
                        (linked && std::filesystem::is_regular_file(core::native_path(entry.path), error))) {
                        anyFiles = true;
                        continue;
                    }
                    if (!linked && entry.kind != core::vfs::native_entry_kind::DIRECTORY) {
                        continue;
                    }
                    const std::string name = support::utf8_from_path(entry.path.filename());
                    if (name.starts_with('.')) {
                        continue;
                    }
                    std::string path = relative.empty() ? name : std::format("{}/{}", relative, name);
                    if (linked) {
                        links.push_back(path);
                    } else {
                        pending.emplace_back(entry.path, path);
                    }
                    found.push_back(std::move(path));
                }
                if (anyFiles) {
                    withFiles.push_back(relative);
                }
            }
            std::sort(found.begin(), found.end());
            std::sort(links.begin(), links.end());
            std::sort(withFiles.begin(), withFiles.end());
            return found;
        }
    }

    struct asset_folder_list::pass {
        std::mutex mutex = {};
        u64 databaseRevision = 0;
        std::vector<std::string> withFiles = {};
        std::vector<std::string> links = {};
        std::optional<std::vector<std::string>> found = std::nullopt;   // a finished pass's folders, until taken over
        std::atomic<bool> running = false;
    };

    asset_folder_list::asset_folder_list() :
        mPass(std::make_shared<pass>()) {}

    asset_folder_list::~asset_folder_list() = default;

    bool asset_folder_list::is_link(std::string_view path) const {
        return std::binary_search(mLinks.begin(), mLinks.end(), path);
    }

    bool asset_folder_list::has_files(std::string_view path, u64 sinceRevision) const {
        return mFilesRevision >= sinceRevision && std::binary_search(mWithFiles.begin(), mWithFiles.end(), path);
    }

    void asset_folder_list::removed(std::string_view path, u64 revision) {
        const auto inside = [path](std::string_view item) {
            return item == path || (item.starts_with(path) && item.size() > path.size() && item[path.size()] == '/');
        };
        std::erase_if(mFolders, inside);
        std::erase_if(mLinks, inside);
        std::erase_if(mWithFiles, inside);
        mPass = std::make_shared<pass>();
        mPassRevision = revision;
        mListedRevision = revision;
    }

    void asset_folder_list::forget_before(u64 revision) {
        if (mListed && mListedRevision == revision) {
            return;
        }
        mPass = std::make_shared<pass>();
        mFolders.clear();
        mLinks.clear();
        mWithFiles.clear();
        mStarted = false;
        mListed = false;
    }

    bool follow_folder_move(std::string &path, const editor_context::asset_folder_moves &moves) {
        for (std::string_view root = path; !root.empty(); root = core::vfs::path_utils::parent(root)) {
            const auto found = moves.find(root);
            if (found != moves.end()) {
                path.replace(0, root.size(), found->second);
                return true;
            }
        }
        return false;
    }

    void asset_folder_list::moved(const editor_context::asset_folder_moves &moves, u64 revision) {
        for (auto *paths : {&mFolders, &mLinks, &mWithFiles}) {
            for (auto &path : *paths) {
                follow_folder_move(path, moves);
            }
            std::ranges::sort(*paths);
        }
        mPass = std::make_shared<pass>();
        mPassRevision = revision;
        mListedRevision = revision;
    }

    bool asset_folder_list::update(editor_context &context, u64 databaseRevision) {
        bool changed = false;
        const f64 now = core::default_clock().now_seconds();
        const u64 revision = context.asset_folder_revision();
        const u64 generation = context.scene_generation();
        const engine::project *project = context.project();
        bool due = !mStarted || revision != mPassRevision || databaseRevision != mRequestedRevision ||
          now - mPassStart >= FOLDER_PASS_SECONDS;
        // Opening a project moves the scene's generation on, so the path is not made on every draw.
        if (due || generation != mSceneGeneration) {
            mSceneGeneration = generation;
            std::filesystem::path assets = project != nullptr ? project->assets_directory() : std::filesystem::path();
            if (assets != mAssets) {
                mAssets = std::move(assets);
                // A pass for the old folder keeps what it shared with the list, and what it finds goes with that.
                mPass = std::make_shared<pass>();
                changed = !mFolders.empty();
                mFolders.clear();
                mLinks.clear();
                mWithFiles.clear();
                mStarted = false;
                mListed = false;
                due = true;
            }
        }
        {
            const std::scoped_lock lock(mPass->mutex);
            if (mPass->found.has_value()) {
                changed = changed || !mListed || *mPass->found != mFolders || mLinks != mPass->links;
                mFolders = std::move(*mPass->found);
                mLinks = std::move(mPass->links);
                mWithFiles = std::move(mPass->withFiles);
                mFilesRevision = mPass->databaseRevision;
                mListedRevision = mPassRevision;
                mListed = true;
                mPass->found.reset();
            }
        }
        core::jobs::job_system *jobs = context.engine_context().jobs;
        if (!due || jobs == nullptr || project == nullptr || mPass->running.load(std::memory_order_acquire)) {
            return changed;
        }
        mStarted = true;
        mRequestedRevision = databaseRevision;
        mPassStart = now;
        mPassRevision = revision;
        mPass->running.store(true, std::memory_order_release);
        // LOW, as the file watcher's: a main-thread wait never runs it inside a frame.
        (void) jobs->schedule([shared = mPass, root = mAssets, databaseRevision]() {
            std::vector<std::string> links = {};
            std::vector<std::string> withFiles = {};
            std::optional<std::vector<std::string>> found = folders_below(root, links, withFiles);
            if (found.has_value()) {
                const std::scoped_lock lock(shared->mutex);
                shared->found = std::move(found);
                shared->links = std::move(links);
                shared->withFiles = std::move(withFiles);
                shared->databaseRevision = databaseRevision;
            }
            shared->running.store(false, std::memory_order_release);
        }, core::jobs::job_priority::LOW);
        return changed;
    }
}
