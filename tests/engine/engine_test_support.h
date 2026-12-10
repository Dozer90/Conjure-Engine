#pragma once

// Shared helpers of the engine tests (docs/design/06_engine_loop.md 10): the headless configuration every
// application test starts from (null devices, forced delta, the shader index conjure_shaders wrote) and its
// software-adapter off-screen variant for the [gpu] cases, the
// wall-clock bounded wait on work a frame count does not bound (step_until), probe subsystems and layers that
// record the calls they receive into a shared log, a scratch project written into a temp_directory, and the
// phase names used by the sequence tests.

#include "conjure/testing/doctest.h"

#include "conjure/testing/temp_directory.h"

#include "conjure/core/clock.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"
#include "conjure/ecs/scheduler.h"
#include "conjure/ecs/system_phase.h"
#include "conjure/engine/application.h"
#include "conjure/engine/application_desc.h"
#include "conjure/engine/engine_config.h"
#include "conjure/engine/engine_context.h"
#include "conjure/engine/engine_subsystem.h"
#include "conjure/engine/layer.h"
#include "conjure/engine/project.h"
#include "conjure/platform/event.h"

#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace engine_test {

    /// <summary>
    /// Where conjure_shaders wrote index.json (CONJURE_TEST_SHADER_DIR); empty when the build did not set it.
    /// </summary>
    [[nodiscard]] std::filesystem::path shader_directory();

    /// <summary>
    /// engine_config::headless_defaults() with the test shader directory, two inline-less workers, audio on
    /// the null backend and physics enabled; rendering stays off (enable_null_rendering turns it on).
    /// </summary>
    [[nodiscard]] conjure::engine::engine_config headless_config();

    /// <summary>
    /// The same configuration with every job run inline (workerCount 0): the deterministic variant.
    /// </summary>
    [[nodiscard]] conjure::engine::engine_config inline_config();

    /// <summary>
    /// Turns rendering on with the null device so extraction and render_frame run headless, with GPU validation
    /// OFF whatever the build's default level.
    /// </summary>
    void enable_null_rendering(conjure::engine::engine_config &config);

    /// <summary>
    /// inline_config() as a headless runtime rendering on D3D12's software adapter (WARP), the backend named
    /// explicitly, into a width x height off-screen target showing 'debugView'. GPU validation is OFF: WARP runs
    /// without the Graphics Tools the debug layer needs. A case starting from it requires
    /// precondition::SOFTWARE_GPU_ADAPTER, whose D3D12-only probe this file installs (a skip, 77, where D3D12 is not
    /// compiled).
    /// </summary>
    [[nodiscard]] conjure::engine::engine_config software_offscreen_config(
      conjure::u32 width,
      conjure::u32 height,
      conjure::engine::offscreen_debug_view debugView = conjure::engine::offscreen_debug_view::NONE
    );

    /// <summary>
    /// The wall time step_until gives a condition by default: far more than a load needs on a heavily loaded
    /// machine, and well inside the module's CTest timeout, so work that never completes fails its case instead
    /// of hanging it.
    /// </summary>
    inline constexpr conjure::f64 STEP_UNTIL_TIMEOUT_SECONDS = 60.0;

    /// <summary>
    /// The least real time step_until leaves between two frames, as a real frame loop leaves time between frames: a
    /// loop that spins can outrun the job workers on a loaded machine and starve the work it waits for. The
    /// operating system rounds the pause up to its timer resolution, on Windows often 10 to 16 ms for a process
    /// that asks for no finer one, so a wait of many frames takes seconds.
    /// </summary>
    inline constexpr conjure::f64 STEP_UNTIL_PAUSE_SECONDS = 0.001;

    /// <summary>
    /// Steps 'app' with step_frame() until 'ready' holds, for a condition that waits on work a frame count does not
    /// bound: an asset load (its CPU stage runs as a job, and each asset_manager::update() stops finalising once
    /// asset_manager_desc::finaliseBudgetSeconds of wall time have passed, so a load queued behind others needs
    /// more frames the slower the machine), audio decoding, a file write. A condition that only the frames
    /// themselves advance steps a fixed number of frames instead. A wait on an asset load waits for
    /// asset_handle::is_terminal() and then requires LOADED, so that a load that fails ends the wait at once instead
    /// of at the deadline. 'ready' is checked once before the first frame and after every frame; after a frame
    /// that leaves it false and the deadline not yet reached, step_until pauses at least STEP_UNTIL_PAUSE_SECONDS
    /// of real time before the next frame. At least one frame runs before the deadline can end the wait, and a
    /// condition that holds after the deadline has passed counts as met. Returns the number of frames stepped.
    /// Fails with step_frame()'s error when a frame fails, with core::error_code::TIMEOUT once 'timeoutSeconds'
    /// have passed on 'clock' since the call and 'ready' still does not hold, and with
    /// core::error_code::INVALID_ARGUMENT, before stepping, for an empty 'ready' or a negative or non-finite
    /// timeout. 'clock' measures the deadline only; the pause between frames is real time.
    /// </summary>
    [[nodiscard]] conjure::core::result<conjure::u32> step_until(
      conjure::engine::application &app,
      const std::function<bool()> &ready,
      conjure::f64 timeoutSeconds = STEP_UNTIL_TIMEOUT_SECONDS,
      conjure::core::clock &clock = conjure::core::default_clock()
    );

    /// <summary>
    /// True when this build has the scripting module, so that the application owns a scripting subsystem.
    /// </summary>
    [[nodiscard]] bool scripting_module_built() noexcept;

    /// <summary>
    /// An application descriptor over a configuration (no project, no clock override).
    /// </summary>
    [[nodiscard]] conjure::engine::application_desc make_desc(const conjure::engine::engine_config &config);

    /// <summary>
    /// Writes a minimal project.json (name, assets root, optional startup scene) into a directory and loads
    /// it. The assets root ("assets" by default; relative to the directory or absolute) is created.
    /// </summary>
    [[nodiscard]] conjure::engine::project write_project(
      const std::filesystem::path &directory,
      std::string_view name,
      std::string_view startupScene = {},
      std::string_view extraJson = {},
      const std::filesystem::path &assetsRoot = "assets"
    );

    /// <summary>
    /// A subsystem that records every call into a shared log as "<name>.<call>" and fails startup,
    /// post_startup or register_systems on demand.
    /// </summary>
    class probe_subsystem final : public conjure::engine::engine_subsystem {
        private:
            std::string mName = {};
            std::vector<std::string> *mLog = nullptr;
            bool mFailStartup = false;
            bool mFailPostStartup = false;
            bool mFailRegisterSystems = false;
            bool mStarted = false;

        public:
            probe_subsystem(
              std::string name,
              std::vector<std::string> &log,
              bool failStartup = false,
              bool failPostStartup = false,
              bool failRegisterSystems = false
            );
            ~probe_subsystem() override;

        public:
            [[nodiscard]] std::string_view name() const noexcept override;
            [[nodiscard]] conjure::core::result<void> startup(conjure::engine::engine_context &context) override;
            [[nodiscard]] conjure::core::result<void> post_startup(conjure::engine::engine_context &context) override;
            [[nodiscard]] conjure::core::result<void> register_systems(
              conjure::ecs::scheduler &scheduler,
              conjure::engine::engine_context &context
            ) override;
            void begin_frame(conjure::engine::engine_context &context) override;
            void end_frame(conjure::engine::engine_context &context) override;
            void shutdown(conjure::engine::engine_context &context) override;

            [[nodiscard]] bool is_started() const noexcept {
                return mStarted;
            }
    };

    /// <summary>
    /// A layer that records its callbacks into a shared log and optionally consumes events or fails to attach.
    /// </summary>
    class probe_layer final : public conjure::engine::layer {
        private:
            std::vector<std::string> *mLog = nullptr;
            bool mConsumeEvents = false;
            bool mFailAttach = false;
            conjure::u32 mUpdates = 0;

        public:
            probe_layer(
              std::string name,
              std::vector<std::string> &log,
              bool consumeEvents = false,
              bool failAttach = false
            );
            ~probe_layer() override;

        public:
            [[nodiscard]] conjure::core::result<void> on_attach(conjure::engine::engine_context &context) override;
            void on_detach(conjure::engine::engine_context &context) override;
            void on_frame_begin(conjure::engine::engine_context &context) override;
            void on_update(conjure::engine::engine_context &context) override;
            void on_imgui(conjure::engine::engine_context &context) override;
            void on_imgui_end(conjure::engine::engine_context &context) override;
            void on_frame_end(conjure::engine::engine_context &context) override;
            [[nodiscard]] bool on_event(
              conjure::engine::engine_context &context,
              const conjure::platform::event &event
            ) override;

            [[nodiscard]] conjure::u32 updates() const noexcept {
                return mUpdates;
            }
    };

    /// <summary>
    /// Adds one EXCLUSIVE probe system per phase that appends "<phase>" (or "<phase>:<label>") to the log
    /// when it runs; the UPDATE and LATE_UPDATE probes carry RUNS_WHILE_PAUSED only when 'pausedProbes'.
    /// </summary>
    void add_phase_probes(
      conjure::ecs::scheduler &scheduler,
      std::vector<std::string> &log,
      std::string_view label = {},
      bool pausedProbes = false
    );

    /// <summary>
    /// The entries of 'log' that start with 'prefix'.
    /// </summary>
    [[nodiscard]] std::vector<std::string> filter_log(const std::vector<std::string> &log, std::string_view prefix);
}
