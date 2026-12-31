#pragma once

#include "conjure/testing/doctest.h"

#include "conjure/assets/asset_cache.h"
#include "conjure/assets/asset_database.h"
#include "conjure/assets/asset_importer.h"
#include "conjure/assets/asset_loader.h"
#include "conjure/assets/asset_manager.h"
#include "conjure/assets/asset_source.h"
#include "conjure/assets/asset_type_registry.h"
#include "conjure/assets/asset_types.h"
#include "conjure/assets/cooked_blob.h"
#include "conjure/assets/file_watcher.h"
#include "conjure/core/clock.h"
#include "conjure/core/jobs/job_system.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"
#include "conjure/core/vfs/file_system.h"
#include "conjure/core/vfs/memory_file_system.h"

#include <array>
#include <atomic>
#include <cstddef>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// Shared fixtures of the assets tests (docs/design/05_assets.md 7): a deterministic `test_asset`
// type whose source format is plain text, importers that declare dependencies and sub-assets from
// that text, a loader that can be told to fail or to block, the probe_file_system that counts and
// fails file system calls, and the pipeline_fixture wiring a memory file system, the registries,
// the database, the cache and a manager together.
//
// Source text format of a test asset (one directive per line, everything else is content):
//   dep <uuid>                 a dependency on another asset
//   dep-path <asset path>      a dependency resolved through import_context::find_asset_by_path
//   sub <name>                 a sub-asset named <name> whose payload is "<name>:" + the content
//   side <relative path>       a side file read through import_context::read_side_file
//   fail                       the importer fails
//   warn <text>                the importer adds a warning

namespace conjure::assets::testing {

    /// <summary>
    /// The published payload of a test asset.
    /// </summary>
    struct test_asset {
        std::string content = {};
        std::vector<asset_id> dependencies = {};
        u32 finaliseCount = 0;
    };

    /// <summary>
    /// A second type so type mismatches can be tested.
    /// </summary>
    struct other_asset {
        std::string content = {};
    };

    /// <summary>
    /// Shared switches read by test loaders. Reset by pipeline_fixture.
    /// </summary>
    struct loader_controls {
        std::atomic<bool> failLoadCpu = false;
        std::atomic<bool> failFinalise = false;
        std::atomic<bool> blockLoadCpu = false;    // load_cpu spins until released
        std::atomic<u32> loadCpuCalls = 0;
        std::atomic<u32> finaliseCalls = 0;
        std::atomic<i32> liveCountedAssets = 0;     // counted_asset instances alive (moved-from included)
    };

    [[nodiscard]] loader_controls &controls() noexcept;

    /// <summary>
    /// A test_asset with this content cannot be held: the finalise of every test_asset that depends on it fails,
    /// as the join of a file fails on a prefab that makes it too deep.
    /// </summary>
    inline constexpr std::string_view UNHOLDABLE_CONTENT = "unholdable";

    /// <summary>
    /// Payload wrapper that counts live instances so retirement can be observed.
    /// </summary>
    struct counted_asset;
}

CONJURE_DECLARE_ASSET_TYPE(conjure::assets::testing::test_asset, "conjure.test.asset");
CONJURE_DECLARE_ASSET_TYPE(conjure::assets::testing::other_asset, "conjure.test.other");
CONJURE_DECLARE_ASSET_TYPE(conjure::assets::testing::counted_asset, "conjure.test.counted");

namespace conjure::assets::testing {

    struct counted_asset {
        std::string content = {};

        counted_asset() {
            controls().liveCountedAssets.fetch_add(1, std::memory_order_relaxed);
        }
        explicit counted_asset(std::string text) :
            content(std::move(text)) {
            controls().liveCountedAssets.fetch_add(1, std::memory_order_relaxed);
        }
        counted_asset(const counted_asset &other) :
            content(other.content) {
            controls().liveCountedAssets.fetch_add(1, std::memory_order_relaxed);
        }
        counted_asset(counted_asset &&other) noexcept :
            content(std::move(other.content)) {
            controls().liveCountedAssets.fetch_add(1, std::memory_order_relaxed);
        }
        counted_asset &operator=(const counted_asset &) = default;
        counted_asset &operator=(counted_asset &&) noexcept = default;
        ~counted_asset() {
            controls().liveCountedAssets.fetch_sub(1, std::memory_order_relaxed);
        }
    };

    /// <summary>
    /// Imports the text format above into test_asset blobs. Extensions ".ta" and ".txt".
    /// </summary>
    class test_importer final : public asset_importer {
        public:
            static constexpr std::string_view ID = "conjure.test.text";

        private:
            u32 mVersion = 1;

        public:
            test_importer(u32 version = 1);
            ~test_importer() override;

        public:
            [[nodiscard]] std::string_view id() const noexcept override;
            [[nodiscard]] u32 version() const noexcept override;
            [[nodiscard]] std::span<const std::string_view> extensions() const noexcept override;
            [[nodiscard]] core::json::document default_settings() const override;
            [[nodiscard]] core::result<import_output> import(import_context &context) const override;
    };

    /// <summary>
    /// Always fails. Extension ".bad".
    /// </summary>
    class failing_importer final : public asset_importer {
        public:
            static constexpr std::string_view ID = "conjure.test.failing";

        public:
            failing_importer();
            ~failing_importer() override;

        public:
            [[nodiscard]] std::string_view id() const noexcept override;
            [[nodiscard]] u32 version() const noexcept override;
            [[nodiscard]] std::span<const std::string_view> extensions() const noexcept override;
            [[nodiscard]] core::result<import_output> import(import_context &context) const override;
    };

    /// <summary>
    /// Loader of test_asset: the payload text is the content; dependencies come from the context.
    /// </summary>
    class test_loader final : public typed_asset_loader<test_asset, test_asset> {
        public:
            test_loader();
            ~test_loader() override;

        protected:
            [[nodiscard]] core::result<test_asset> load_cpu_typed(
              const load_context &context,
              std::span<const std::byte> payloadBytes
            ) const override;
            [[nodiscard]] core::result<test_asset> finalise_typed(
              const finalise_context &context,
              test_asset &&intermediate
            ) const override;
            [[nodiscard]] std::optional<test_asset> create_fallback_typed() const override;
    };

    /// <summary>
    /// Loader of other_asset (no fallback).
    /// </summary>
    class other_loader final : public typed_asset_loader<other_asset, other_asset> {
        public:
            other_loader();
            ~other_loader() override;

        protected:
            [[nodiscard]] core::result<other_asset> load_cpu_typed(
              const load_context &context,
              std::span<const std::byte> payloadBytes
            ) const override;
            [[nodiscard]] core::result<other_asset> finalise_typed(
              const finalise_context &context,
              other_asset &&intermediate
            ) const override;
    };

    /// <summary>
    /// Loader of counted_asset.
    /// </summary>
    class counted_loader final : public typed_asset_loader<counted_asset, counted_asset> {
        public:
            counted_loader();
            ~counted_loader() override;

        protected:
            [[nodiscard]] core::result<counted_asset> load_cpu_typed(
              const load_context &context,
              std::span<const std::byte> payloadBytes
            ) const override;
            [[nodiscard]] core::result<counted_asset> finalise_typed(
              const finalise_context &context,
              counted_asset &&intermediate
            ) const override;
    };

    /// <summary>
    /// Registers test_asset, other_asset and counted_asset (with the given flags for test_asset).
    /// </summary>
    void register_test_types(asset_type_registry &types, asset_type_flags testAssetFlags = asset_type_flags::NONE);

    /// <summary>
    /// Bytes of a string.
    /// </summary>
    [[nodiscard]] std::vector<std::byte> bytes_of(std::string_view text);

    /// <summary>
    /// String of a byte range.
    /// </summary>
    [[nodiscard]] std::string text_of(std::span<const std::byte> bytes);

    /// <summary>
    /// Moves a source and its .meta on the file system alone, as a file manager or git does while the editor
    /// runs: the database is not told. The target's folder is created. Fails the case on error.
    /// </summary>
    void move_outside_editor(core::vfs::file_system &fileSystem, std::string_view from, std::string_view to);

    /// <summary>
    /// Copies a source and its .meta the same way, so the copy carries the original's uuid.
    /// </summary>
    void copy_outside_editor(core::vfs::file_system &fileSystem, std::string_view from, std::string_view to);

    /// <summary>
    /// A blob of test_asset type with the given content and dependencies, hashes computed.
    /// </summary>
    [[nodiscard]] cooked_blob make_test_blob(
      const asset_id &id,
      std::string_view content,
      std::vector<asset_id> dependencies = {},
      asset_type_id type = asset_type_traits<test_asset>::id()
    );

    /// <summary>
    /// A deterministic uuid for tests (never null).
    /// </summary>
    [[nodiscard]] asset_id test_id(u64 index) noexcept;

    /// <summary>
    /// Runs update() until nothing is pending, bounded to 'maxUpdates' calls; returns the calls.
    /// </summary>
    u32 settle(asset_manager &manager, u32 maxUpdates = 64);

    /// <summary>
    /// How long a case waits for a job-system worker to reach a parking_source: wall time, as a loaded machine
    /// can leave a worker unscheduled for a while.
    /// </summary>
    constexpr f64 PARKED_WAIT_TIMEOUT_SECONDS = 60.0;

    /// <summary>
    /// Yields until 'ready' holds or 'timeoutSeconds' have passed on 'clock' since the call. Returns the
    /// predicate's final value, so a wait that timed out fails the case instead of hanging it. 'clock' measures
    /// the deadline only. An empty 'ready' fails the case.
    /// </summary>
    [[nodiscard]] bool spin_until(
      const std::function<bool()> &ready,
      f64 timeoutSeconds = PARKED_WAIT_TIMEOUT_SECONDS,
      core::clock &clock = core::default_clock()
    );

    /// <summary>
    /// Where a parking_source holds worker threads: in contains(), which a load job asks before it reads its
    /// blob, or in read().
    /// </summary>
    enum class park_point : u8 {
        CONTAINS,
        READ,
    };

    /// <summary>
    /// The switches of a parking_source, shared with the case that drives it. Declared before whatever owns the
    /// source (a fixture's manager), so they outlive it.
    /// </summary>
    struct parking_controls {
        std::atomic<bool> park = false;                  // the park point holds worker threads while set
        std::atomic<u32> callsInProgress = 0;            // calls of the park point running now, held or not
        std::atomic<bool> destroyedDuringCall = false;   // the source died while a call of the park point ran
    };

    /// <summary>
    /// A memory source whose park point holds every thread but the main thread while its controls say park, so
    /// a case decides when a load job goes on and what the source holds by then. It records whether it was
    /// destroyed while a call of the park point ran (the use-after-free swap_source() used to allow).
    /// </summary>
    class parking_source final : public asset_source {
        private:
            memory_asset_source mInner = {};
            parking_controls *mControls = nullptr;
            park_point mPoint = park_point::READ;

        public:
            parking_source(parking_controls &controls, park_point point);
            ~parking_source() override;

            parking_source(const parking_source &) = delete;
            parking_source &operator=(const parking_source &) = delete;

        public:
            /// <summary>
            /// The blobs the source serves; changing them never parks.
            /// </summary>
            [[nodiscard]] memory_asset_source &inner() noexcept {
                return mInner;
            }

            [[nodiscard]] bool contains(const asset_id &id) const noexcept override;
            [[nodiscard]] std::optional<asset_type_id> type_of(const asset_id &id) const noexcept override;
            [[nodiscard]] std::optional<asset_id> find_by_path(std::string_view assetPath) const override;
            [[nodiscard]] core::result<cooked_blob> read(const asset_id &id) const override;

        private:
            void begin_call(park_point point) const noexcept;
            void end_call(park_point point) const noexcept;
    };

    /// <summary>
    /// Stops a parking_source's controls from parking when the scope ends, so a case that stops early never
    /// leaves a worker held while a manager's shutdown waits for its job. Declared after the fixture, so it runs
    /// first.
    /// </summary>
    class park_release {
        private:
            parking_controls *mControls = nullptr;

        public:
            explicit park_release(parking_controls &controls);
            ~park_release();

            park_release(const park_release &) = delete;
            park_release &operator=(const park_release &) = delete;
    };

    /// <summary>
    /// A file system that forwards to another one, counts the calls a case asks about and can fail chosen
    /// ones, so a case can state "this edit opened one cached file", "the second write is refused" or "the
    /// disk fills up during the second write" through the engine's own file system interface. Safe from any
    /// thread: import jobs call it from
    /// workers. The calls without an operation (stat, exists, enumerate, read_text_file, remove_all,
    /// create_directories) are forwarded only. A file it opens reports its reads back, so the probe must
    /// outlive every file it handed out.
    /// </summary>
    class probe_file_system final : public core::vfs::file_system {
        public:
            /// <summary>
            /// The calls a case can count and fail.
            /// </summary>
            enum class operation : u8 {
                OPEN_READ,
                READ_FILE,
                WRITE_FILE,
                WRITE_FILE_ATOMIC,
                RENAME,
                REMOVE,
            };

        private:
            static constexpr usize OPERATION_COUNT = 6;

            struct call {
                operation kind = operation::OPEN_READ;
                std::string path = {};
            };

            struct before_rule {
                operation kind = operation::OPEN_READ;
                usize remaining = 0;
                std::function<void()> callback = {};
            };

            struct failure_rule {
                std::string pathPart = {};
                usize remaining = 0;       // matching calls until the one that fails; 0 when there is no rule
                bool leavesHalf = false;   // WRITE_FILE only: the failing write stores half of its bytes first
            };

            struct file_read {
                std::string path = {};
                usize bytes = 0;   // what one read_at asked for
            };

            struct shown_file {
                std::string innerPath = {};
                std::string shownPath = {};
            };

            class probed_file;

            core::vfs::file_system *mInner = nullptr;
            mutable std::mutex mMutex = {};
            usize mOpenReads = 0;                                        // guarded by mMutex
            usize mPeakReads = 0;                                        // guarded by mMutex
            std::vector<call> mCalls = {};                              // guarded by mMutex
            std::vector<file_read> mReads = {};                         // guarded by mMutex
            std::array<failure_rule, OPERATION_COUNT> mFailures = {};   // guarded by mMutex
            std::vector<shown_file> mShown = {};                        // guarded by mMutex
            before_rule mBefore = {};                                   // guarded by mMutex

        public:
            explicit probe_file_system(core::vfs::file_system &inner);
            ~probe_file_system() override;

        public:
            /// <summary>
            /// Calls of 'kind' whose path (for RENAME: the destination) contains 'pathPart', since the last
            /// reset_counts(). A call that a rule failed is counted too.
            /// </summary>
            [[nodiscard]] usize count(operation kind, std::string_view pathPart) const;

            /// <summary>
            /// The most bytes one read_at asked for on a file opened through open_read() whose path contains
            /// 'pathPart', since the last reset_counts(); 0 when nothing was read. "This file was read in
            /// pieces" is a bound on it.
            /// </summary>
            [[nodiscard]] usize largest_read(std::string_view pathPart) const;

            /// <summary>
            /// The bytes all those reads asked for together.
            /// </summary>
            [[nodiscard]] u64 bytes_read(std::string_view pathPart) const;

            /// <summary>
            /// Most simultaneous open_read handles since reset_counts, including short-lived preflight reads.
            /// </summary>
            [[nodiscard]] usize peak_reads() const;

            /// <summary>
            /// Forgets the counted calls and the measured reads.
            /// </summary>
            void reset_counts();

            /// <summary>
            /// Runs one callback on the calling thread before the nth later call of this kind, even if it
            /// will fail. The callback can change a file between two operations. Replaces any pending callback.
            /// </summary>
            void before_call(operation kind, usize nth, std::function<void()> callback);

            /// <summary>
            /// The nth (1-based) later call of 'kind' whose path contains 'pathPart' fails with
            /// core::error_code::IO_FAILURE and does not reach the inner file system: a call the backend
            /// refuses outright, which leaves nothing behind. One rule per kind: a second one replaces the
            /// first, and a rule that has fired is gone.
            /// </summary>
            void fail_call(operation kind, std::string_view pathPart, usize nth);

            /// <summary>
            /// The nth (1-based) later write_file whose path contains 'pathPart' stores the first half of its
            /// bytes in the inner file system and then fails with core::error_code::IO_FAILURE: a disk that
            /// fills up in the middle of a write, which leaves a part of the file. It is the WRITE_FILE rule, so
            /// it replaces a fail_call() for WRITE_FILE and is replaced by one.
            /// </summary>
            void fail_write_halfway(std::string_view pathPart, usize nth);

            void clear_failures();

            /// <summary>
            /// From now on enumerate() lists the inner file 'innerPath' as 'shownPath' instead, and stat(),
            /// exists(), read_file() and open_read() of 'shownPath' reach that file: a file under a name no
            /// file system here would create ("x.", "what?.ta"), as another program leaves one on a platform
            /// that takes the name. Every other call is forwarded as it is.
            /// </summary>
            void show_as(std::string_view innerPath, std::string_view shownPath);

            [[nodiscard]] core::result<std::vector<std::byte>> read_file(std::string_view path) override;
            [[nodiscard]] core::result<std::string> read_text_file(std::string_view path) override;
            [[nodiscard]] core::result<void> write_file(
              std::string_view path,
              std::span<const std::byte> data
            ) override;
            [[nodiscard]] core::result<void> write_file_atomic(
              std::string_view path,
              std::span<const std::byte> data
            ) override;
            [[nodiscard]] core::result<core::vfs::file_stat> stat(std::string_view path) override;
            [[nodiscard]] bool exists(std::string_view path) override;
            [[nodiscard]] core::result<void> enumerate(
              std::string_view directory,
              core::vfs::enumerate_flags flags,
              const core::vfs::enumerate_callback &callback
            ) override;
            [[nodiscard]] core::result<void> rename(std::string_view from, std::string_view to) override;
            [[nodiscard]] core::result<void> remove(std::string_view path) override;
            [[nodiscard]] core::result<void> remove_all(std::string_view path) override;
            [[nodiscard]] core::result<void> create_directories(std::string_view path) override;
            [[nodiscard]] core::result<std::unique_ptr<core::vfs::file>> open_read(std::string_view path) override;
            [[nodiscard]] bool is_read_only() const noexcept override;

        private:
            /// <summary>
            /// Records the call and answers with the error of the rule it sets off, if any. 'leavesHalf' is
            /// set when that rule is a fail_write_halfway() one.
            /// </summary>
            [[nodiscard]] core::result<void> admit(operation kind, std::string_view path, bool *leavesHalf = nullptr);

            void note_read(std::string_view path, usize bytes);

            /// <summary>
            /// The inner path of a file show_as() gave another name, or 'path' itself.
            /// </summary>
            [[nodiscard]] std::string inner_path(std::string_view path) const;
    };

    /// <summary>
    /// Selects the pipeline_fixture whose database, cache and snapshot work through its probe_file_system.
    /// </summary>
    struct probed_database_tag {
        explicit probed_database_tag() = default;
    };

    inline constexpr probed_database_tag PROBED_DATABASE{};

    /// <summary>
    /// A watcher that hands out the changes a case queued, in the order it queued them: for an event order the
    /// memory file system cannot produce, such as a rename that only changes letter case on a disk that
    /// ignores case. add_root() and snapshot() do nothing, and every poll() counts as one look at the files.
    /// </summary>
    class scripted_file_watcher final : public file_watcher {
        private:
            std::vector<file_change> mQueued = {};
            u64 mPolls = 0;

        public:
            scripted_file_watcher();
            ~scripted_file_watcher() override;

        public:
            /// <summary>
            /// Adds one change to what the next poll() hands out.
            /// </summary>
            void queue(file_change_kind kind, std::string_view path);

            void add_root(std::string_view rootPath) override;
            [[nodiscard]] core::result<void> snapshot() override;
            void poll(std::vector<file_change> &outChanges) override;

            [[nodiscard]] u64 pass_count() const noexcept override {
                return mPolls;
            }
    };

    /// <summary>
    /// A complete editor-side pipeline over a memory file system.
    /// </summary>
    class pipeline_fixture {
        public:
            std::shared_ptr<core::vfs::memory_file_system> fileSystem =
              std::make_shared<core::vfs::memory_file_system>();
            probe_file_system probe{*fileSystem};   // the database's file system in a probed fixture, else unused
            core::jobs::job_system jobs = {};
            importer_registry importers = {};
            std::unique_ptr<asset_database> database = nullptr;
            std::unique_ptr<asset_manager> manager = nullptr;

        public:
            pipeline_fixture(u32 workerCount = 0, asset_type_flags testAssetFlags = asset_type_flags::NONE);

            /// <summary>
            /// The same pipeline with the database built over 'probe'. Cases still write their sources through
            /// 'fileSystem', so only the engine's own calls are counted.
            /// </summary>
            explicit pipeline_fixture(
              probed_database_tag probed,
              u32 workerCount = 0,
              asset_type_flags testAssetFlags = asset_type_flags::NONE
            );

            /// <summary>
            /// The same pipeline with its sources, database and cache on a file system of the case's own (a real
            /// directory), which must outlive the fixture. 'fileSystem' and write_source() are not used then:
            /// the case writes its sources through its own file system, under "assets/".
            /// </summary>
            explicit pipeline_fixture(
              core::vfs::file_system &ownFileSystem,
              u32 workerCount = 0,
              asset_type_flags testAssetFlags = asset_type_flags::NONE
            );
            ~pipeline_fixture();

            pipeline_fixture(const pipeline_fixture &) = delete;
            pipeline_fixture &operator=(const pipeline_fixture &) = delete;

        public:
            /// <summary>
            /// Writes a source under assets/ and returns its asset path ("assets://<relative>").
            /// </summary>
            std::string write_source(std::string_view relativePath, std::string_view text);

            /// <summary>
            /// scan() + import_stale(); fails the case on error.
            /// </summary>
            void scan_and_import();

            /// <summary>
            /// The uuid of a source by relative path (requires a scan). Fails the case when unknown.
            /// </summary>
            [[nodiscard]] asset_id id_of(std::string_view relativePath) const;

            [[nodiscard]] const asset_cache &cache() const noexcept {
                return *database->cache();
            }

        private:
            void start(core::vfs::file_system &databaseFileSystem, u32 workerCount, asset_type_flags testAssetFlags);
    };

    /// <summary>
    /// Flips one bit in the last byte of an asset's cached file, as a disk error would. The header stays whole
    /// and the file keeps its size, so only a full read, which hashes the payload, finds the damage. Fails the
    /// case when the file cannot be read or written.
    /// </summary>
    void damage_cached_payload(pipeline_fixture &fixture, const asset_id &id);

    /// <summary>
    /// The same for a callback that engine code runs, where a failed REQUIRE would throw through engine frames:
    /// false when the file cannot be read or written.
    /// </summary>
    [[nodiscard]] bool try_damage_cached_payload(pipeline_fixture &fixture, const asset_id &id);

    /// <summary>
    /// Copies every .meta under assets/ from one fixture to the other, so that both projects use the same uuids.
    /// Fails the case when one cannot be copied, or when there is none.
    /// </summary>
    void share_metas(const pipeline_fixture &from, pipeline_fixture &to);
}
