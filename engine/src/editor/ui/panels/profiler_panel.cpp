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

        /// <summary>The board at 946 px leaves 346 px for three columns. Shrink the plot first.</summary>
        void wide_frame(
          kit::property_section &section,
          const kit::sparkline_props &plot,
          const engine::frame_stats &stats,
          f32 scale
        ) {
            const kit::rect area = section.place(math::vec2(0.0f, 80.0f * scale));
            const f32 graph = std::min(area.width() - 366.0f * scale, std::round(area.width() * 560.0f / 926.0f));
            const math::vec2 corner(area.min.x, area.min.y + 2.0f * scale);
            kit::sparkline(
              profiler_panel::FRAME_PLOT_KEY,
              plot,
              kit::rect::at(corner, math::vec2(graph, 78.0f * scale))
            );
            const f32 start = area.min.x + graph + 20.0f * scale;
            const f32 gap = 14.0f * scale;
            const f32 width = (area.max.x - start - 2.0f * gap) / 3.0f;
            const auto cell = [&](usize index, std::string_view name, std::string_view value) {
                const f32 x = start + std::round(static_cast<f32>(index % 3) * (width + gap));
                const f32 y = area.min.y + (index < 3 ? 2.0f : 44.0f) * scale;
                const kit::rect top = kit::rect::at(math::vec2(x, y), math::vec2(width, 16.0f * scale));
                const math::vec2 below(x, y + 18.0f * scale);
                const kit::rect bottom = kit::rect::at(below, math::vec2(width, 18.0f * scale));
                kit::label({name, kit::type_role::CAPTION, kit::colour_token::MUTED}, top);
                kit::label({value, kit::type_role::MONO, kit::colour_token::STRONG}, bottom);
            };
            const auto &sample = stats.latest();
            const f32 working = std::max(sample.frameMilliseconds - sample.pacerSleepMilliseconds, 0.0f);
            const f32 mean = stats.average_frame_milliseconds(profiler_panel::AVERAGE_FRAMES);
            value_text text = {};
            cell(0, TIME_LABEL, write_value(text, "{:.2f} ms", sample.frameMilliseconds));
            cell(1, AVERAGE_LABEL, write_value(text, "{:.2f} ms", mean));
            cell(2, "Working", write_value(text, "{:.2f} ms", working));
            cell(3, FIXED_STEPS_LABEL, write_value(text, "{}", sample.fixedSteps));
            cell(4, JOBS_LABEL, write_value(text, "{}", sample.jobsExecuted));
            cell(5, DROPPED_LABEL, sample.droppedFixedTime ? "Yes" : "No");
        }

        void wide_phases(kit::property_section &section, const engine::frame_sample &sample, f32 scale) {
            const auto &kit = kit::require_kit();
            const kit::rect header = section.header();
            value_text text = {};
            const auto sleep = write_value(text, "{:.3f} ms", sample.pacerSleepMilliseconds);
            const f32 end = header.max.x - kit.tokens().px(kit::metric::PAD_CONTROL);
            const f32 begin = end - kit.metrics().measure(kit::type_role::MONO, sleep).x;
            const kit::rect caption{header.min, math::vec2(begin - 4.0f * scale, header.max.y)};
            const kit::rect value{math::vec2(begin, header.min.y), math::vec2(end, header.max.y)};
            kit::label({PACER_LABEL, kit::type_role::BODY, kit::colour_token::MUTED, kit::text_align::RIGHT}, caption);
            kit::label({sleep, kit::type_role::MONO, kit::colour_token::MUTED}, value);
            if (!section.open()) {
                return;
            }
            // Pacing is idle time. Only work (including Submit) sets the scale for comparison.
            const f32 longest = std::max(sample.submitMilliseconds, std::ranges::max(sample.phaseMilliseconds));
            constexpr usize COUNT = PHASE_LABELS.size() + 1;
            constexpr usize ROWS = (COUNT + 1) / 2;
            const f32 height = 20.0f * scale;
            const kit::rect area = section.place(math::vec2(0.0f, static_cast<f32>(ROWS) * height));
            const f32 gap = 28.0f * scale;
            const f32 width = std::floor((area.width() - gap) * 0.5f);
            const f32 timeWidth = std::max(66.0f * scale, kit.metrics().measure(kit::type_role::MONO, "1000.000 ms").x);
            for (usize index = 0; index < COUNT; ++index) {
                const bool submit = index == PHASE_LABELS.size();
                const f32 amount = submit ? sample.submitMilliseconds : sample.phaseMilliseconds[index];
                const auto name = submit ? SUBMIT_LABEL : PHASE_LABELS[index];
                const f32 x = index < ROWS ? area.min.x : area.max.x - width;
                const f32 y = area.min.y + static_cast<f32>(index % ROWS) * height;
                const kit::rect label = kit::rect::at(math::vec2(x, y), math::vec2(86.0f * scale, height));
                const kit::rect time = kit::rect::at(
                  math::vec2(x + width - timeWidth, y), math::vec2(timeWidth, height)
                );
                const kit::rect bar{
                  math::vec2(label.max.x + 10.0f * scale, y + 6.0f * scale),
                  math::vec2(time.min.x - 10.0f * scale, y + 14.0f * scale)
                };
                const f32 share = longest > 0.0f ? std::max(0.01f, amount / longest) : 0.0f;
                kit::label({name, kit::type_role::BODY, kit::colour_token::MUTED}, label);
                kit::progress({.fraction = share}, bar);
                const auto ms = write_value(text, "{:.3f} ms", amount);
                kit::label({ms, kit::type_role::MONO, kit::colour_token::BODY_TEXT, kit::text_align::RIGHT}, time);
            }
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
        // keep 190 px.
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
        const f32 scale = kit.tokens().scale;
        const bool wide = kit::available_width() >= 720.0f * scale;
        kit::property_grid grid(GRID_KEY, props);
        {
            kit::property_section section(grid, FRAME_SECTION, {.title = "Frame"});
            if (section.open()) {
                // The sparkline keeps its sample tooltip in both layouts.
                const kit::sparkline_props plot = {
                  .values = std::span<const f32>(mHistory.data(), mSamplesPlotted),
                  .minimum = 0.0f,
                  .maximum = std::max(FRAME_PLOT_MINIMUM_TOP, latest.frameMilliseconds * FRAME_PLOT_HEADROOM),
                  .label = "frame ms",
                  .unit = "ms",
                };
                if (wide) {
                    wide_frame(section, plot, stats, scale);
                } else {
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
        }
        {
            kit::property_section section(grid, PHASES_SECTION, {.title = "Phases"});
            if (wide) {
                wide_phases(section, latest, scale);
            } else if (section.open()) {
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
        // Only an editor that can run scripts has managed figures to show: not one with --no-scripting, not one without
        // .NET, not a build without scripting.
        if (!context.can_run_scripts()) {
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
