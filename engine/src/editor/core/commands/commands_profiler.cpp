#include "editor/core/commands/command_support.h"

#include "conjure/core/platform_detect.h"
#include "conjure/ecs/scheduler.h"
#include "conjure/ecs/system_phase.h"
#include "conjure/ecs/world.h"
#include "conjure/engine/application.h"
#include "conjure/engine/engine_context.h"
#include "conjure/engine/engine_time.h"
#include "conjure/engine/frame_stats.h"

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    #include "conjure/renderer/renderer.h"
#endif

#include <algorithm>
#include <array>
#include <utility>

// profiler.* (docs/design/04_editor.md 4.4, 7): the engine's frame_stats ring averaged over the last n frames,
// the per-system timings of the scheduler's last run (systems), the per-phase breakdown of the latest sample
// (phases), the managed heap figures of the latest sample (managedAllocatedBytes, managedHeapBytes, managedCollections
// and managedFullCollections: what the main thread allocated on the managed heap, the heap's size after the frame and
// the collections in it; 0 without a ready script host or in a build without scripting) and the renderer's counters
// when a renderer exists. gpuMs sums the renderer's per-pass GPU timings and is null without a device that measures
// them (render_stats::gpuTimed: the null device's timer queries read 0) and for a frame with a pass that went untimed
// (render_stats::passTimingsWhole). cpuMs, averageCpuMs and history are a frame's time less the pacer's sleep
// (pacerSleepMs), as the Scene panel and the debug overlay count it: a frame's whole time includes that sleep, which is
// most of the frame in a paced session.

namespace conjure::editor::support {

    namespace {
        constexpr u32 MAX_FRAMES = static_cast<u32>(engine::frame_stats::HISTORY_SIZE);

        /// <summary>
        /// The CPU's share of a frame: its whole time less what the frame pacer slept at its end.
        /// </summary>
        [[nodiscard]] f32 cpu_milliseconds(const engine::frame_sample &sample) noexcept {
            return std::max(sample.frameMilliseconds - sample.pacerSleepMilliseconds, 0.0f);
        }

        core::result<command_outcome> profiler_frame_stats(command_invocation &invocation) {
            editor_context &context = invocation.context;
            CONJURE_TRY_ASSIGN(const u32 framesRequested, u32_or(invocation.args, "frames", 60));
            if (framesRequested == 0) {
                return invalid_args("args.frames: expected at least 1");
            }
            const u32 frames = std::min(framesRequested, MAX_FRAMES);
            const engine::frame_stats &stats = context.engine().stats();
            const engine::frame_sample &latest = stats.latest();
            const usize available = std::min<usize>(frames, stats.sample_count());

            core::json::document phases = core::json::document::array();
            std::array<f32, ecs::SYSTEM_PHASE_COUNT> phaseAverages = {};
            f32 fixedStepsTotal = 0.0f;
            f64 cpuTotal = 0.0;
            u32 droppedFixedTime = 0;
            for (usize age = 0; age < available; ++age) {
                const engine::frame_sample &sample = stats.sample_at(age);
                cpuTotal += static_cast<f64>(cpu_milliseconds(sample));
                for (u32 phase = 0; phase < ecs::SYSTEM_PHASE_COUNT; ++phase) {
                    phaseAverages[phase] += sample.phaseMilliseconds[phase];
                }
                fixedStepsTotal += static_cast<f32>(sample.fixedSteps);
                droppedFixedTime += sample.droppedFixedTime ? 1u : 0u;
            }
            const f32 divisor = available == 0 ? 1.0f : static_cast<f32>(available);
            for (u32 phase = 0; phase < ecs::SYSTEM_PHASE_COUNT; ++phase) {
                phases.push_back(core::json::object({
                  {"name", ecs::to_string(static_cast<ecs::system_phase>(phase))},
                  {"ms", latest.phaseMilliseconds[phase]},
                  {"averageMs", phaseAverages[phase] / divisor},
                }));
            }
            // The design's systems: [{name, ms}] are the scheduler's systems, in phase and stage order.
            core::json::document systems = core::json::document::array();
            const ecs::scheduler *scheduler = context.engine_context().scheduler;
            if (scheduler != nullptr) {
                for (u32 phase = 0; phase < ecs::SYSTEM_PHASE_COUNT; ++phase) {
                    const ecs::system_phase systemPhase = static_cast<ecs::system_phase>(phase);
                    for (const ecs::system_timing &timing : scheduler->last_timings(systemPhase)) {
                        systems.push_back(core::json::object({
                          {"name", timing.name.to_string()},
                          {"phase", ecs::to_string(systemPhase)},
                          {"ms", static_cast<f64>(timing.microseconds) / 1000.0},
                        }));
                    }
                }
            }
            core::json::document history = core::json::document::array();
            for (usize age = available; age > 0; --age) {
                history.push_back(cpu_milliseconds(stats.sample_at(age - 1)));
            }

            core::json::document result = core::json::object({
              {"frame", context.frame_index()},
              {"frames", available},
              {"cpuMs", cpu_milliseconds(latest)},
              {"averageCpuMs", static_cast<f32>(cpuTotal / static_cast<f64>(divisor))},
              {"submitMs", latest.submitMilliseconds},
              {"pacerSleepMs", latest.pacerSleepMilliseconds},
              {"fixedSteps", latest.fixedSteps},
              {"averageFixedSteps", fixedStepsTotal / divisor},
              {"droppedFixedTimeFrames", droppedFixedTime},
              {"jobsExecuted", latest.jobsExecuted},
              {"frameMemoryHighWater", latest.frameMemoryHighWater},
              {"managedAllocatedBytes", latest.managedAllocatedBytes},
              {"managedHeapBytes", latest.managedHeapBytes},
              {"managedCollections", latest.managedCollections},
              {"managedFullCollections", latest.managedFullCollections},
              {"systems", systems},
              {"phases", phases},
              {"history", history},
              {"entityCount", context.world().entity_count()},
              {"simulationTime", context.engine().time().time},
              {"fixedStepIndex", context.engine().time().fixedStepIndex},
            });
            result.set_null("gpuMs");
            result.set("drawCalls", 0);
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
            if (context.renderer() != nullptr) {
                const renderer::render_stats &render = context.renderer()->stats();
                // Only a whole frame's timings: a sum missing an untimed pass would read as a short frame.
                if (render.gpuTimed && render.passTimingsWhole && !render.passTimings.empty()) {
                    f64 gpuMilliseconds = 0.0;
                    for (const renderer::pass_timing &timing : render.passTimings) {
                        gpuMilliseconds += static_cast<f64>(timing.gpuMilliseconds);
                    }
                    result.set("gpuMs", gpuMilliseconds);
                }
                result.set("drawCalls", render.drawCalls);
                result.set(
                  "renderer",
                  core::json::object({
                    {"viewsRendered", render.viewsRendered},
                    {"viewsSkipped", render.viewsSkipped},
                    {"passesExecuted", render.passesExecuted},
                    {"drawCalls", render.drawCalls},
                    {"dispatches", render.dispatches},
                    {"instancesDrawn", render.instancesDrawn},
                    {"instancesCulled", render.instancesCulled},
                    {"trianglesDrawn", render.trianglesDrawn},
                    {"lightsRendered", render.lightsRendered},
                    // What the frame clamped, every frame: the WARN about it is logged once, when it starts.
                    {"lightsDropped", render.lightsDropped},
                    {"spritesDropped", render.spritesDropped},
                    {"msaaSampleCount", render.msaaSampleCount},
                    // Game UI lists drawn and refused, and commands refused: where a HUD that does not show went
                    // (for example a target that is not display-referred).
                    {"uiListsDrawn", render.uiListsDrawn},
                    {"uiListsRefused", render.uiListsRefused},
                    {"uiCommandsRefused", render.uiCommandsRefused},
                    // Game pictures no camera drew, cleared and given only the game UI (a title or menu scene).
                    {"uiOnlyViews", render.uiOnlyViews},
                  })
                );
            }
#endif
            command_outcome outcome = {};
            outcome.result = std::move(result);
            return outcome;
        }
    }

    void register_profiler_commands(command_registry &registry) {
        add_command(
          registry,
          make_command(
            "profiler.frame_stats",
            "Get Frame Statistics",
            "Frame timings: the latest frame's CPU time (cpuMs), its average over the last n frames (averageCpuMs) "
            "and its history, all without the frame pacer's sleep (pacerSleepMs), per-system ({name, phase, ms}) and "
            "per-phase milliseconds, the GPU time when the device reports it, fixed steps, renderer counters, "
            "the entity count and the managed heap figures (managed*: the latest frame's main-thread allocation, heap "
            "size and collections; 0 without a ready script host). simulationTime and fixedStepIndex are the engine's "
            "clocks (engine_time.time and fixedStepIndex) since the engine started, which project.open restarts; they "
            "are not the play session's clocks play.state reports.",
            R"({"type":"object","properties":{"frames":{"type":"integer","minimum":1}}})",
            R"({"type":"object","properties":{"cpuMs":{"type":"number","description":"the latest frame's time )"
            R"(less the frame pacer's sleep, in milliseconds"},)"
            R"("averageCpuMs":{"type":"number","description":"cpuMs averaged over the frames reported"},)"
            R"("history":{"type":"array","items":{"type":"number"},)"
            R"("description":"cpuMs of each frame reported, oldest first"},)"
            R"("pacerSleepMs":{"type":"number",)"
            R"("description":"what the frame pacer slept at the end of the latest frame; 0 in an unpaced session"},)"
            R"("gpuMs":{"type":["number","null"]},)"
            R"("systems":{"type":"array"},"phases":{"type":"array"},)"
            R"("drawCalls":{"type":"integer"},"entityCount":{"type":"integer"},)"
            R"("managedAllocatedBytes":{"type":"integer","description":"bytes the main thread allocated on the )"
            R"(managed heap in the latest frame (exact; threads scripts start are not counted); 0 without a ready )"
            R"(script host"},)"
            R"("managedHeapBytes":{"type":"integer",)"
            R"("description":"the managed heap size after the latest frame, in bytes; 0 without a ready script host"},)"
            R"("managedCollections":{"type":"integer",)"
            R"("description":"garbage collections of any generation in the latest frame"},)"
            R"("managedFullCollections":{"type":"integer",)"
            R"("description":"generation 2 collections in the latest frame"},)"
            R"("renderer":{"type":"object","description":"the last frame's renderer counters, in a session with )"
            R"(a renderer: viewsRendered, viewsSkipped, passesExecuted, drawCalls, dispatches, instancesDrawn, )"
            R"(instancesCulled, trianglesDrawn, lightsRendered, lightsDropped, spritesDropped, msaaSampleCount, )"
            R"(uiListsDrawn, uiListsRefused, uiCommandsRefused and uiOnlyViews; viewsSkipped, lightsDropped, )"
            R"(spritesDropped, uiListsRefused and uiCommandsRefused count what the frame left out, every frame, while )"
            R"(the log warns once when that starts; msaaSampleCount is the MSAA sample count the frame's views )"
            R"(rendered with after the device's fallback, 1 when no view rendered; uiListsDrawn and uiListsRefused )"
            R"(count the game UI lists drawn and not drawn, uiCommandsRefused the commands refused inside them; the )"
            R"(log names the reason; uiOnlyViews counts the game pictures no camera view drew into, each cleared to )"
            R"(black and given only the game UI, which viewsRendered does not count"},)"
            R"("simulationTime":{"type":"number",)"
            R"("description":"the engine's scaled seconds since it started, which project.open restarts"},)"
            R"("fixedStepIndex":{"type":"integer",)"
            R"("description":"the engine's fixed steps since it started, which project.open restarts"}},)"
            R"("additionalProperties":true})",
            command_flags::READ_ONLY,
            &profiler_frame_stats
          )
        );
    }
}
