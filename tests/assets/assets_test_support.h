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
#include "conjure/core/clock.h"
#include "conjure/core/jobs/job_system.h"
#include "conjure/core/vfs/memory_file_system.h"

#include <atomic>
#include <cstddef>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// Shared fixtures of the assets tests (docs/design/05_assets.md 7): a deterministic `test_asset`
// type whose source format is plain text, importers that declare dependencies and sub-assets from
// that text, a loader that can be told to fail or to block, and the pipeline_fixture wiring a
// memory file system, the registries, the database, the cache and a manager together.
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
    /// A complete editor-side pipeline over a memory file system.
    /// </summary>
    class pipeline_fixture {
        public:
            std::shared_ptr<core::vfs::memory_file_system> fileSystem =
              std::make_shared<core::vfs::memory_file_system>();
            core::jobs::job_system jobs = {};
            importer_registry importers = {};
            std::unique_ptr<asset_database> database = nullptr;
            std::unique_ptr<asset_manager> manager = nullptr;

        public:
            pipeline_fixture(u32 workerCount = 0, asset_type_flags testAssetFlags = asset_type_flags::NONE);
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
    };
}
