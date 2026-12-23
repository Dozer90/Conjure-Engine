#include "conjure/editor/ui/panels/profiler_panel.h"

#include "editor/ui/display_text.h"

#include "conjure/editor/kit/kit.h"

#include "conjure/ecs/system_phase.h"
#include "conjure/ecs/world.h"
#include "conjure/engine/application.h"
#include "conjure/engine/frame_stats.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <format>
#include <span>
#include <string_view>
#include <utility>

namespace conjure::editor::ui {

    namespace {
        // The frame-time plot's top: at least two 60 Hz frames' worth, and half again the latest frame, so the newest
        // sample never touches it.
        constexpr f32 FRAME_PLOT_MINIMUM_TOP = 33.3f;
        constexpr f32 FRAME_PLOT_HEADROOM = 1.5f;

        constexpr std::string_view PROFILER_PANEL_STRIP_KEY = "tools";
        constexpr std::string_view GRID_KEY = "stats";

        // The sections and their rows' keys (the frame record finds them by these).
        constexpr std::string_view FRAME_SECTION = "frame";
        constexpr std::string_view PHASES_SECTION = "phases";
        constexpr std::string_view WORLD_SECTION = "world";
        constexpr std::string_view SCRIPTS_SECTION = "scripts";

        constexpr std::array<std::string_view, ecs::SYSTEM_PHASE_COUNT> PHASE_LABELS = {
            "Frame begin", "Fixed update", "Physics step", "Fixed end", "Update", "Late update", "Transform", "Sync",
            "Extract", "Frame end",
        };

        // The labels of the other rows, which the label slot is measured for with the phases'.
        constexpr std::string_view TIME_LABEL = "Time";
        constexpr std::string_view AVERAGE_LABEL = "Average";
        constexpr std::string_view FIXED_STEPS_LABEL = "Fixed steps";
        constexpr std::string_view JOBS_LABEL = "Jobs";
        constexpr std::string_view DROPPED_LABEL = "Dropped time";
        constexpr std::string_view SUBMIT_LABEL = "Submit";
        constexpr std::string_view PACER_LABEL = "Pacer sleep";
        constexpr std::string_view ENTITIES_LABEL = "Entities";
        constexpr std::string_view MEMORY_LABEL = "Frame memory";
        constexpr std::string_view ALLOCATED_LABEL = "Allocated";
        constexpr std::string_view HEAP_LABEL = "Heap";
        constexpr std::string_view COLLECTIONS_LABEL = "Collections";
        constexpr std::array<std::string_view, 12> PROFILER_ROW_LABELS = {
            TIME_LABEL, AVERAGE_LABEL, FIXED_STEPS_LABEL, JOBS_LABEL, DROPPED_LABEL, SUBMIT_LABEL, PACER_LABEL,
            ENTITIES_LABEL, MEMORY_LABEL, ALLOCATED_LABEL, HEAP_LABEL, COLLECTIONS_LABEL,
        };

        /// <summary>
        /// The longest text a row's value holds ("16.67 ms over 60 frames", a memory size in KiB), in bytes.
        /// </summary>
        constexpr usize VALUE_TEXT_SIZE = 64;

        using value_text = std::array<char, VALUE_TEXT_SIZE>;

        /// <summary>
        /// Formats into a fixed buffer, so steady frames allocate nothing for their numbers; the part written (cut at
        /// the buffer's end).
        /// </summary>
        template <typename... ArgumentTypes>
        [[nodiscard]] std::string_view write_value(
          value_text &buffer,
          std::format_string<ArgumentTypes...> format,
          ArgumentTypes &&...arguments
        ) {
            const auto written = std::format_to_n(
              buffer.data(),
              static_cast<std::ptrdiff_t>(buffer.size()),
              format,
              std::forward<ArgumentTypes>(arguments)...
            );
            const usize length = std::min(static_cast<usize>(std::max<std::ptrdiff_t>(written.size, 0)), buffer.size());
            return std::string_view(buffer.data(), length);
        }

        /// <summary>
        /// The width of the widest row label (BODY), in pixels at 100 % as kit::property_grid_props::labelWidth takes
        /// it, half a pixel more so the slot the kit rounds at its scale holds it.
        /// </summary>
        [[nodiscard]] f32 profiler_panel_widest_label(const kit::kit_context &kit) {
            f32 widest = 0.0f;
            const auto measure = [&](std::string_view label) {
                widest = std::max(widest, kit.metrics().measure(kit::type_role::BODY, label).x);
            };
            for (const std::string_view label : PHASE_LABELS) {
                measure(label);
            }
            for (const std::string_view label : PROFILER_ROW_LABELS) {
                measure(label);
            }
            return std::ceil((widest + 0.5f) / kit.tokens().scale);
        }

        /// <summary>
        /// A read-only row: its label and its value in MONO (numbers line up in the code font's cells).
        /// </summary>
        void stat_row(
          kit::property_section &section,
          std::string_view key,
          std::string_view label,
          std::string_view text
        ) {
            const kit::property_row row(section, key, {.label = label});
            kit::label({.text = text, .role = kit::type_role::MONO}, row.line(0));
        }
    }

    profiler_panel::profiler_panel() :
        editor_panel("Profiler", false) {}

    profiler_panel::~profiler_panel() = default;

    std::string_view profiler_panel::phase_label(u32 phase) noexcept {
        return phase < PHASE_LABELS.size() ? PHASE_LABELS[phase] : std::string_view();
    }

    void profiler_panel::decorate(editor_context &context, kit::panel_shell &shell) {
        (void) context;
        shell.set_flush(true);
    }

    void profiler_panel::draw_contents(editor_context &context, kit::panel_shell &shell) {
        // A stock ImGui widget here would show the canary (04b 3.16.7): the panel draws with the kit alone.
        const kit::stock_canary_scope canary;
        const engine::frame_stats &stats = context.engine().stats();
        {
            kit::toolbar_strip strip(PROFILER_PANEL_STRIP_KEY, kit::strip_size::TOOL);
            if (kit::checkbox(PAUSE_KEY, {.label = "Pause", .checked = mPaused})) {
                mPaused = !mPaused;
            }
            (void) kit::tooltip("Holds the plot on the frames it shows; the numbers stay live");
        }
        // Kept per panel, so a paused plot holds this panel's last frames.
        if (!mPaused) {
            const usize count = std::min<usize>(stats.sample_count(), mHistory.size());
            for (usize index = 0; index < count; ++index) {
                mHistory[index] = stats.sample_at(count - 1 - index).frameMilliseconds;
            }
            mSamplesPlotted = static_cast<u32>(count);
        }
        if (!shell.begin_content()) {
            return;
        }
        const engine::frame_sample &latest = stats.latest();
        value_text text = {};
        // The label slot holds the widest label ("Frame memory" is wider than the kit's 78 px), as long as the values
        // keep 3.16.3's 198 px.
        const kit::kit_context &kit = kit::require_kit();
        const f32 room = kit::property_label_room(std::max(0.0f, kit::available_width()), kit.tokens());
        // The tool row's line is the first section's rule: one line between them, not two (the v11 images).
        const kit::property_grid_props props = {
          .pinColumn = false,
          .labelWidth = std::min(profiler_panel_widest_label(kit), room),
          .firstRule = false,
          .resizable = true,
          .persistScope = "profiler",
        };
        kit::property_grid grid(GRID_KEY, props);
        {
            kit::property_section section(grid, FRAME_SECTION, {.title = "Frame"});
            if (section.open()) {
                // The frame times as the kit's sparkline (3.16.4, replacing ImGui's PlotLines), 80 px tall across the
                // section; its tooltip reads the sample under the pointer.
                const kit::sparkline_props plot = {
                  .values = std::span<const f32>(mHistory.data(), mSamplesPlotted),
                  .minimum = 0.0f,
                  .maximum = std::max(FRAME_PLOT_MINIMUM_TOP, latest.frameMilliseconds * FRAME_PLOT_HEADROOM),
                  .label = "frame ms",
                  .unit = "ms",
                };
                kit::sparkline(FRAME_PLOT_KEY, plot);
                stat_row(section, "time", TIME_LABEL, write_value(text, "{:.2f} ms", latest.frameMilliseconds));
                const usize averaged = std::min<usize>(AVERAGE_FRAMES, stats.sample_count());
                stat_row(section, "average", AVERAGE_LABEL, write_value(
                  text,
                  "{:.2f} ms over {} {}",
                  stats.average_frame_milliseconds(AVERAGE_FRAMES),
                  averaged,
                  display::noun_for(averaged, "frame", "frames")
                ));
                stat_row(section, "fixed_steps", FIXED_STEPS_LABEL, write_value(text, "{}", latest.fixedSteps));
                stat_row(section, "jobs", JOBS_LABEL, write_value(text, "{}", latest.jobsExecuted));
                stat_row(section, "dropped", DROPPED_LABEL, latest.droppedFixedTime ? "Yes" : "No");
            }
        }
        {
            kit::property_section section(grid, PHASES_SECTION, {.title = "Phases"});
            if (section.open()) {
                for (u32 phase = 0; phase < ecs::SYSTEM_PHASE_COUNT; ++phase) {
                    const std::string_view key = ecs::to_string(static_cast<ecs::system_phase>(phase));
                    stat_row(section, key, phase_label(phase), write_value(
                      text,
                      "{:.3f} ms",
                      latest.phaseMilliseconds[phase]
                    ));
                }
                stat_row(section, "submit", SUBMIT_LABEL, write_value(text, "{:.3f} ms", latest.submitMilliseconds));
                stat_row(section, "pacer_sleep", PACER_LABEL, write_value(
                  text,
                  "{:.3f} ms",
                  latest.pacerSleepMilliseconds
                ));
            }
        }
        {
            kit::property_section section(grid, WORLD_SECTION, {.title = "World"});
            if (section.open()) {
                stat_row(section, "entities", ENTITIES_LABEL, write_value(text, "{}", context.world().entity_count()));
                stat_row(section, "memory", MEMORY_LABEL, write_value(
                  text,
                  "{} KiB high water",
                  latest.frameMemoryHighWater / 1024
                ));
            }
        }
        // Only an editor with a script runtime has managed figures to show (not --no-scripting, not a build without
        // scripting). The rows read 0 while no script host is ready, as the debug overlay's do.
        if (context.scripting() == nullptr) {
            return;
        }
        kit::property_section section(grid, SCRIPTS_SECTION, {.title = "Scripts"});
        if (!section.open()) {
            return;
        }
        // Exact bytes, not KiB: a leak of one small object a frame has to show.
        stat_row(section, "managed_allocated", ALLOCATED_LABEL, write_value(
          text,
          "{} B this frame",
          latest.managedAllocatedBytes
        ));
        stat_row(section, "managed_heap", HEAP_LABEL, write_value(text, "{} KiB", latest.managedHeapBytes / 1024));
        stat_row(section, "managed_collections", COLLECTIONS_LABEL, write_value(
          text,
          "{} this frame ({} full)",
          latest.managedCollections,
          latest.managedFullCollections
        ));
    }
}
