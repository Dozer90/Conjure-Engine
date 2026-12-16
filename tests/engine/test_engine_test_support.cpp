#include "conjure/testing/doctest.h"

#include "conjure/testing/assert_capture.h"
#include "conjure/testing/log_capture.h"
#include "engine_test_support.h"

#include "conjure/assets/asset_loader.h"
#include "conjure/assets/asset_manager.h"
#include "conjure/assets/asset_ref.h"
#include "conjure/assets/asset_source.h"
#include "conjure/assets/asset_type_registry.h"
#include "conjure/assets/asset_types.h"
#include "conjure/assets/cooked_blob.h"
#include "conjure/core/clock.h"
#include "conjure/core/error.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"
#include "conjure/core/uuid.h"
#include "conjure/engine/application.h"
#include "conjure/engine/engine_config.h"
#include "conjure/engine/engine_error.h"

#include <chrono>
#include <cstddef>
#include <format>
#include <functional>
#include <limits>
#include <memory>
#include <span>
#include <string>
#include <thread>
#include <utility>
#include <vector>

// engine_test::step_until (engine_test_support.h): the wait the engine tests use for work a frame count does not
// bound. The deadline cases run on a manual clock the condition itself advances, so the frames they step are
// exact; the regression case reproduces, on the real clock, an asset load that needs more frames than any fixed
// count the tests used to allow. engine_test::software_offscreen_config: the configuration of the [gpu] off-screen
// cases passes engine_config::validate.

using namespace conjure;
using namespace conjure::engine;
using namespace conjure::testing;

namespace {

    /// <summary>
    /// An asset whose finalise takes longer than the asset manager's per-update finalise budget.
    /// </summary>
    struct slow_finalise_asset {
        u32 size = 0;
    };
}

CONJURE_DECLARE_ASSET_TYPE(slow_finalise_asset, "conjure.test.engine.slow_finalise");

namespace {

    /// <summary>
    /// How much longer than the default asset_manager_desc::finaliseBudgetSeconds (the budget of the application's
    /// asset manager) a slow finalise sleeps: every finalise exhausts the update's budget, so one update finalises
    /// one slow asset, however fast or slow the machine is.
    /// </summary>
    constexpr f64 SLOW_FINALISE_MARGIN_SECONDS = 0.001;

    /// <summary>
    /// The longest fixed frame count an engine test waited for an asset load before code sweep FT3.
    /// </summary>
    constexpr u32 OLD_FRAME_BOUND = 16;

    /// <summary>
    /// Loader of slow_finalise_asset: the payload size is the value; finalise first sleeps the default finalise
    /// budget and SLOW_FINALISE_MARGIN_SECONDS.
    /// </summary>
    class slow_finalise_loader final : public assets::typed_asset_loader<slow_finalise_asset, slow_finalise_asset> {
        public:
            slow_finalise_loader() = default;
            ~slow_finalise_loader() override = default;

        protected:
            [[nodiscard]] core::result<slow_finalise_asset> load_cpu_typed(
              const assets::load_context &,
              std::span<const std::byte> payloadBytes
            ) const override {
                slow_finalise_asset asset = {};
                asset.size = static_cast<u32>(payloadBytes.size());
                return asset;
            }

            [[nodiscard]] core::result<slow_finalise_asset> finalise_typed(
              const assets::finalise_context &,
              slow_finalise_asset &&intermediate
            ) const override {
                const assets::asset_manager_desc defaults = {};
                std::this_thread::sleep_for(
                  std::chrono::duration<f64>(defaults.finaliseBudgetSeconds + SLOW_FINALISE_MARGIN_SECONDS)
                );
                return std::move(intermediate);
            }
    };

    /// <summary>
    /// The cooked blob of one slow_finalise_asset.
    /// </summary>
    [[nodiscard]] assets::cooked_blob slow_blob(const assets::asset_id &id) {
        assets::cooked_blob_header header = {};
        header.type = assets::asset_type_traits<slow_finalise_asset>::id();
        header.typeVersion = 1;
        header.importerVersion = 1;
        header.id = id;
        return assets::make_cooked_blob(header, {}, std::vector<std::byte>(4, std::byte{0x5A}));
    }
}

TEST_SUITE("engine/engine_test_support") {

    TEST_CASE("step_until - a condition that already holds returns at once without stepping a frame") {
        log_capture logs = {};
        application app(engine_test::make_desc(engine_test::inline_config()));
        CONJURE_REQUIRE_OK(app.initialise());
        u32 calls = 0;
        const core::result<u32> frames = engine_test::step_until(app, [&calls] {
            ++calls;
            return true;
        });
        CONJURE_REQUIRE_OK(frames);
        CHECK(frames.value() == 0);
        CHECK(calls == 1);
        CHECK(app.time().frameIndex == 0);
        app.shutdown();
    }

    TEST_CASE("step_until - steps past the old frame bound until the condition holds and counts the frames") {
        log_capture logs = {};
        application app(engine_test::make_desc(engine_test::inline_config()));
        CONJURE_REQUIRE_OK(app.initialise());
        constexpr u64 WANTED = OLD_FRAME_BOUND + 1;
        const core::result<u32> frames = engine_test::step_until(app, [&app] {
            return app.time().frameIndex >= WANTED;
        });
        CONJURE_REQUIRE_OK(frames);
        CHECK(frames.value() == WANTED);
        CHECK(app.time().frameIndex == WANTED);
        app.shutdown();
    }

    TEST_CASE("step_until - the deadline on the given clock ends a wait whose condition never holds") {
        log_capture logs = {};
        application app(engine_test::make_desc(engine_test::inline_config()));
        CONJURE_REQUIRE_OK(app.initialise());
        core::manual_clock clock = {};
        // Each check moves the clock a quarter of the timeout: the fourth reaches the deadline, after three frames.
        const core::result<u32> frames = engine_test::step_until(
          app,
          [&clock] {
              clock.advance(0.25);
              return false;
          },
          1.0,
          clock
        );
        CONJURE_CHECK_ERROR(frames, core::error_code::TIMEOUT);
        REQUIRE_FALSE(frames.has_value());
        CHECK(frames.get_error().message().find("3 frame(s)") != std::string::npos);
        CHECK(app.time().frameIndex == 3);
        app.shutdown();
    }

    TEST_CASE("step_until - a condition that holds once the deadline has passed counts as met") {
        log_capture logs = {};
        application app(engine_test::make_desc(engine_test::inline_config()));
        CONJURE_REQUIRE_OK(app.initialise());
        core::manual_clock clock = {};
        // The second check finds the clock past the deadline and the condition holding at the same time.
        const core::result<u32> frames = engine_test::step_until(
          app,
          [&clock] {
              clock.advance(1.0);
              return clock.now_seconds() >= 2.0;
          },
          0.5,
          clock
        );
        CONJURE_REQUIRE_OK(frames);
        CHECK(frames.value() == 1);
        CHECK(app.time().frameIndex == 1);
        app.shutdown();
    }

    TEST_CASE("step_until - a zero timeout still steps one frame before it gives up") {
        log_capture logs = {};
        application app(engine_test::make_desc(engine_test::inline_config()));
        CONJURE_REQUIRE_OK(app.initialise());
        core::manual_clock clock = {};
        u32 calls = 0;
        const core::result<u32> frames = engine_test::step_until(
          app,
          [&calls] {
              ++calls;
              return false;
          },
          0.0,
          clock
        );
        CONJURE_CHECK_ERROR(frames, core::error_code::TIMEOUT);
        CHECK(calls == 2);
        CHECK(app.time().frameIndex == 1);
        app.shutdown();
    }

    TEST_CASE("step_until - a frame that fails ends the wait with the frame's error") {
        application app(engine_test::make_desc(engine_test::inline_config()));
        u32 calls = 0;
        core::result<u32> frames = 0u;
        // Never initialised: the first step_frame() asserts and reports NOT_INITIALISED.
        {
            expect_assert guard = {};
            frames = engine_test::step_until(app, [&calls] {
                ++calls;
                return false;
            });
            CHECK(guard.count() == expected_asserts(1));
        }
        CONJURE_CHECK_ERROR(frames, engine_error::NOT_INITIALISED);
        CHECK(calls == 1);
    }

    TEST_CASE("step_until - refuses an empty condition and a negative or non-finite timeout before stepping") {
        log_capture logs = {};
        application app(engine_test::make_desc(engine_test::inline_config()));
        CONJURE_REQUIRE_OK(app.initialise());
        std::function<bool()> ready = [] {
            return false;
        };
        f64 timeoutSeconds = 1.0;
        SUBCASE("empty condition") {
            ready = nullptr;
        }
        SUBCASE("negative timeout") {
            timeoutSeconds = -0.5;
        }
        SUBCASE("NaN timeout") {
            timeoutSeconds = std::numeric_limits<f64>::quiet_NaN();
        }
        SUBCASE("infinite timeout") {
            timeoutSeconds = std::numeric_limits<f64>::infinity();
        }
        CAPTURE(timeoutSeconds);
        core::manual_clock clock = {};
        const core::result<u32> frames = engine_test::step_until(app, ready, timeoutSeconds, clock);
        CONJURE_CHECK_ERROR(frames, core::error_code::INVALID_ARGUMENT);
        CHECK(app.time().frameIndex == 0);
        app.shutdown();
    }

    TEST_CASE("regression - code sweep FT3 an asset load held back by the finalise budget outlasts a frame count") {
        // The engine tests waited for an asset load by stepping at most a fixed number of frames. Each
        // asset_manager::update() stops finalising once its wall-clock budget is spent, so a load queued behind
        // others needs more frames the slower the machine runs: here every finalise outlasts the budget, which
        // makes the last of these loads need one frame per asset queued before it on any machine.
        log_capture logs = {};
        application app(engine_test::make_desc(engine_test::inline_config()));
        CONJURE_REQUIRE_OK(app.initialise());
        assets::asset_manager &manager = *app.context().assets;
        CONJURE_REQUIRE_OK(manager.types().register_type(
          assets::make_asset_type_desc<slow_finalise_asset>(std::make_unique<slow_finalise_loader>())
        ));

        constexpr u32 QUEUED = OLD_FRAME_BOUND + 4;
        std::vector<assets::asset_id> ids = {};
        std::unique_ptr<assets::memory_asset_source> source = std::make_unique<assets::memory_asset_source>();
        for (u32 index = 0; index < QUEUED; ++index) {
            const assets::asset_id id = core::uuid(0xF73u, static_cast<u64>(index) + 1u);
            source->add(slow_blob(id), std::format("assets://slow/{}.bin", index));
            ids.push_back(id);
        }
        manager.add_source(std::move(source));
        std::vector<assets::asset_handle> handles = {};
        for (const assets::asset_id &id : ids) {
            handles.push_back(manager.load(id));
        }

        const assets::asset_handle &last = handles.back();
        const core::result<u32> frames = engine_test::step_until(app, [&last] {
            return last.is_terminal();
        });
        CONJURE_REQUIRE_OK(frames);
        CHECK(frames.value() > OLD_FRAME_BOUND);
        for (u32 index = 0; index < QUEUED; ++index) {
            CAPTURE(index);
            CHECK(handles[index].state() == assets::asset_state::LOADED);
        }

        // The manager asserts on live handles at shutdown.
        handles.clear();
        app.shutdown();
    }

    TEST_CASE("software_offscreen_config - a headless runtime on the software adapter that validate accepts") {
        const offscreen_debug_view debugView = offscreen_debug_view::AMBIENT_OCCLUSION;
        const engine_config config = engine_test::software_offscreen_config(48, 24, debugView);
        CONJURE_CHECK_OK(config.validate());
        CHECK(config.headless);
        CHECK_FALSE(config.editor);
        CHECK(config.jobs.workerCount == 0);
        CHECK(config.rendering.enabled);
        CHECK(config.rendering.backend == rhi_backend_choice::D3D12);
        CHECK(config.rendering.preferSoftwareAdapter);
        CHECK(config.rendering.gpuValidation == gpu_validation_level::OFF);
        CHECK(config.rendering.offscreenWidth == 48);
        CHECK(config.rendering.offscreenHeight == 24);
        CHECK(config.rendering.offscreenDebugView == debugView);
        CHECK(engine_test::software_offscreen_config(8, 8).rendering.offscreenDebugView == offscreen_debug_view::NONE);
    }
}
