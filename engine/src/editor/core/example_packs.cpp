#include "editor/core/example_store.h"

#include "editor/core/commands/command_support.h"

#include "conjure/core/clock.h"
#include "conjure/core/jobs/dedicated_thread.h"

#include <algorithm>

namespace conjure::editor::examples {
    namespace {
        namespace vfs = core::vfs;
        using kind = vfs::native_entry_kind;
        using support::io_error;

        bool present(const std::filesystem::path &path, kind expected) {
            const auto found = vfs::native_kind_of(path);
            return found.has_value() && found.value() == expected;
        }

        struct download_task {
            std::atomic<u64> received{0};
            std::atomic<bool> done{false};
            std::string error = {};
            core::jobs::dedicated_thread thread; // destroyed first, requests stop and joins

            download_task(
              const std::filesystem::path &engine,
              const std::filesystem::path &root,
              const definition &pack,
              const source &fetch
            ) :
                thread("editor-example", [this, &engine, &root, &pack, &fetch](std::stop_token stop) {
                    receiver out{stop, received};
                    const auto result = install(engine, root, pack, fetch, out);
                    if (!result.has_value()) {
                        error = stop.stop_requested() ? "Download cancelled." : result.get_error().message();
                    }
                    done.store(true, std::memory_order_release);
                }) {}
        };

        class library final : public example_packs {
            private:
                std::filesystem::path mEngine = {};
                std::filesystem::path mRoot = {};
                source mFetch = {};
                std::vector<definition> mPacks = {};
                std::vector<example_pack> mRows = {};
                core::steady_clock mClock = {};
                f64 mRefresh = 0;
                u64 mRevision = 0;
                // All references used by the transfers outlive the threads, even at shutdown.
                std::vector<std::unique_ptr<download_task>> mActive = {};

                [[nodiscard]] usize index(std::string_view id) const {
                    return static_cast<usize>(std::ranges::find(mRows, id, &example_pack::id) - mRows.begin());
                }

            public:
                library(const std::filesystem::path &engine, const std::filesystem::path &config, source fetch) :
                    mEngine(engine), mRoot(config.empty() ? config : config / "examples"), mFetch(std::move(fetch)) {
                    auto loaded = catalogue(engine);
                    if (!loaded.has_value()) {
                        return;
                    }
                    mPacks = std::move(loaded.value());
                    for (const auto &pack : mPacks) {
                        mRows.push_back(pack.entry);
                    }
                    mActive.resize(mRows.size());
                    refresh();
                }

                std::span<const example_pack> entries() const noexcept override {
                    return mRows;
                }

                u64 revision() const noexcept override {
                    return mRevision;
                }

                void refresh() override {
                    mRefresh = mClock.now_seconds() + 1.0;
                    for (usize i = 0; i < mRows.size(); ++i) {
                        if (mActive[i]) {
                            continue;
                        }
                        auto &row = mRows[i];
                        const auto &pack = mPacks[i];
                        const bool folder = !mRoot.empty() && present(mRoot, kind::DIRECTORY);
                        const bool check = folder && (present(mRoot / (pack.digest + ".partial"), kind::DIRECTORY) ||
                          present(mRoot / (pack.digest + ".lock"), kind::REGULAR_FILE));
                        // A stopped editor may have left its lock file and some unpublished files behind.
                        const bool busy = check && !acquire(mRoot, pack).has_value();
                        const bool installed = folder && present(mRoot / pack.digest, kind::DIRECTORY);
                        if (installed != (row.state == example_state::INSTALLED)) {
                            ++mRevision;
                            row.error.clear();
                        }
                        row.state = installed ? example_state::INSTALLED : example_state::AVAILABLE;
                        row.disabledReason.clear();
                        if (mRoot.empty()) {
                            row.disabledReason = "No user settings folder.";
                        } else if (busy) {
                            row.disabledReason = "Another editor is using this example.";
                        } else if (!installed && pack.tag.empty() &&
                                   !present(mEngine / "examples" / archive_name(pack), kind::REGULAR_FILE)) {
                            row.disabledReason = "The local example is missing. Reinstall the editor.";
                        } else if (!installed && !pack.tag.empty() && !mFetch) {
                            row.disabledReason = "Install the system libcurl library to download examples.";
                        }
                    }
                }

                void tick() override {
                    bool changed = false;
                    for (usize i = 0; i < mActive.size(); ++i) {
                        auto &task = mActive[i];
                        if (!task) {
                            continue;
                        }
                        if (!task->done.load(std::memory_order_acquire)) {
                            mRows[i].received = task->received.load(std::memory_order_relaxed);
                            continue;
                        }
                        task->thread.join();
                        mRows[i].received = task->received.load(std::memory_order_relaxed);
                        mRows[i].error = std::move(task->error);
                        task.reset();
                        changed = true;
                    }
                    if (changed || mClock.now_seconds() >= mRefresh) {
                        refresh();
                    }
                }

                core::result<void> download(std::string_view id) override {
                    const auto i = index(id);
                    if (i == mRows.size() || mActive[i]) {
                        return io_error("This example is unavailable or downloading.");
                    }
                    refresh();
                    auto &row = mRows[i];
                    if (!row.disabledReason.empty()) {
                        return io_error(row.disabledReason);
                    }
                    if (row.state == example_state::INSTALLED) {
                        return io_error("This example is already installed.");
                    }
                    vfs::native_file_system config(mRoot.parent_path());
                    if (!config.create_directories("examples").has_value()) {
                        return io_error("Cannot create the examples folder. Check free space and permissions.");
                    }
                    row.received = 0;
                    row.error.clear();
                    row.state = example_state::DOWNLOADING;
                    mActive[i] = std::make_unique<download_task>(mEngine, mRoot, mPacks[i], mFetch);
                    return core::status::success();
                }

                void cancel(std::string_view id) override {
                    const auto i = index(id);
                    if (i < mActive.size() && mActive[i]) {
                        mActive[i]->thread.request_stop();
                    }
                }

                core::result<void> uninstall(std::string_view id) override {
                    const auto i = index(id);
                    if (i == mRows.size() || mActive[i] || mRows[i].state != example_state::INSTALLED) {
                        return io_error("This example is not installed.");
                    }
                    const auto &pack = mPacks[i];
                    CONJURE_TRY_ASSIGN(auto owner, acquire(mRoot, pack));
                    const auto pending = pack.digest + ".partial";
                    if (!vfs::move_native_entry_below(mRoot, pack.digest, pending).has_value()) {
                        refresh();
                        return io_error("Cannot remove this example. Check its folder.");
                    }
                    const auto cleaned = vfs::remove_native_entry_below(mRoot, pending, vfs::native_cleanup::TREE);
                    (void) owner.lock.release_and_remove();
                    refresh();
                    if (!cleaned.has_value()) {
                        return io_error("Example removed. Some files could not be cleaned up.");
                    }
                    return core::status::success();
                }
        };
    }

    std::unique_ptr<example_packs> open(
      const std::filesystem::path &engine,
      const std::filesystem::path &config,
      source fetch
    ) {
        return std::make_unique<library>(engine, config, std::move(fetch));
    }
}
