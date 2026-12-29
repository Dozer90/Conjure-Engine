#pragma once

#include "conjure/engine/command_line.h"
#include "conjure/engine/engine_config.h"
#include "conjure/engine/project.h"

#include "conjure/core/api.h"
#include "conjure/core/clock.h"
#include "conjure/core/result.h"

#include <atomic>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// The application descriptor (docs/design/06_engine_loop.md 2.11, D9): the final, validated configuration
// plus the loaded project and an optional clock override. application never re-reads configuration.

namespace conjure::engine {

    struct engine_context;

    /// <summary>
    /// Milestones a host can report to a supervisor. FRAME follows a completed update, never an attempt.
    /// </summary>
    enum class application_progress : u8 {
        LOADING,
        READY,
        FRAME
    };

    /// <summary>
    /// What is happening now, without any estimate of the work left.
    /// </summary>
    enum class startup_stage : u8 {
        STARTING,
        SCANNING,
        COMPILING
    };

    /// <summary>
    /// A host covering a hidden main window while it starts. Workers can independently report a build
    /// or a failed cover. Only the main thread decides when a frame contains the host's interface.
    /// </summary>
    struct startup_activity {
        std::atomic<bool> scanning = false;
        std::atomic<bool> compiling = false;
        std::atomic<bool> failed = false;
        bool drawn = false;
        // Called on the main thread when the new window has its monitor, before the asset scan.
        std::function<void(const engine_context &)> placed = {};

        /// <summary>
        /// The current operation, independent of the order in which the host samples it.
        /// </summary>
        [[nodiscard]] startup_stage stage() const noexcept {
            if (scanning.load()) {
                return startup_stage::SCANNING;
            }
            return compiling.load() ? startup_stage::COMPILING : startup_stage::STARTING;
        }
    };

    struct CONJURE_API application_desc {
        engine_config config = {};
        std::optional<engine::project> project = std::nullopt;  // qualified: the member's name hides the type
        core::clock *clockOverride = nullptr;                   // tests inject core::manual_clock; null = steady clock
        std::vector<std::string> unrecognisedArguments = {};    // returned to the executable (--exec, --export)
        bool showHelp = false;
        // The runtime host (conjure_runtime) sets it, nothing else: initialise() installs the export's
        // runtime-component listing and opens the runtime-loading startup window before startup step 1, and
        // closes it after step 20 whether startup succeeded or not, so under the gate (enforced in
        // Distribution) nothing loads code after startup (docs/CONVENTIONS.md section 9). Editors and
        // tests leave it false and keep the window open.
        bool runtimeLoadingGate = false;

        /// <summary>
        /// Optional synchronous observer of startup and run(). During LOADING the context is incomplete.
        /// </summary>
        std::function<void(const engine_context &, application_progress)> progress = {};

        // When set, the host shows the main window itself after its first picture.
        std::shared_ptr<startup_activity> opening = {};

        /// <summary>
        /// Performs the whole configuration merge: baseConfig, headless_defaults() when --headless is given
        /// (before the project and the remaining flags), then project.json (when --project names a
        /// directory), then the command-line overrides, then validate(). Fails with BAD_ARGUMENTS, the
        /// project errors or INVALID_CONFIG; a desc with showHelp set is returned without loading anything.
        /// A real --rhi backend together with --headless logs a WARN that the flag has no effect: the merge
        /// leaves a headless run's rendering off, and a host that turns it on (the editor's --offscreen) is held
        /// by engine_config::validate to the null device unless it has an off-screen size or the software
        /// adapter (--software-adapter). --headless leaves scripting.enabled false whatever the project says;
        /// --scripting, applied with the remaining flags, sets it to true.
        /// </summary>
        [[nodiscard]] static core::result<application_desc> from_command_line(
          std::span<const std::string_view> arguments,
          const engine_config &baseConfig
        );

        /// <summary>
        /// The same merge from already parsed options.
        /// </summary>
        [[nodiscard]] static core::result<application_desc> from_options(
          const command_line_options &options,
          const engine_config &baseConfig,
          project_parse_warnings warnings = project_parse_warnings::LOG
        );
    };
}
