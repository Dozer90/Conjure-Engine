#pragma once

#include "conjure/editor/editor_context.h"
#include "conjure/editor/ui/editor_panel.h"

#include "conjure/core/api.h"
#include "conjure/core/types.h"
#include "conjure/engine/frame_stats.h"

#include <array>
#include <string_view>

// The profiler, drawn with the widget kit alone (docs/design/04b_editor_widget_kit.md 3.16.11, phase 4): a tool row
// with Pause, then a property grid of the engine's frame_stats: the Frame section's plot of the frame times (the kit's
// sparkline, 80 px across) over the latest frame's time, the average over the last 60 frames, its fixed steps, jobs
// and whether it dropped fixed time; the Phases section's time of each system phase, the submit and the pacer's sleep
// in the latest frame; the World section's entities and the frame memory's high water; and, only in an editor with a
// script runtime (not --no-scripting, not a build without scripting), the Scripts section's managed figures of the
// latest frame: the bytes the main thread allocated on the managed heap, the heap's size and the collections (all 0
// while no script host is ready). Pause holds the plot on the frames it showed (the numbers stay live).

namespace conjure::editor::ui {

    class CONJURE_API profiler_panel final : public editor_panel {
        public:
            /// <summary>
            /// The key of the frame-time sparkline (tests find it in the kit's frame record).
            /// </summary>
            static constexpr std::string_view FRAME_PLOT_KEY = "frame_ms";

            /// <summary>
            /// The key of the Pause checkbox in the tool row.
            /// </summary>
            static constexpr std::string_view PAUSE_KEY = "pause";

            /// <summary>
            /// The frames the average runs over.
            /// </summary>
            static constexpr usize AVERAGE_FRAMES = 60;

        private:
            std::array<f32, engine::frame_stats::HISTORY_SIZE> mHistory = {};  // chronological, oldest first
            u32 mSamplesPlotted = 0;
            bool mPaused = false;

        public:
            profiler_panel();
            ~profiler_panel() override;

        public:
            /// <summary>
            /// Begins the body flush: the property grid keeps its own padding (3.16.3).
            /// </summary>
            void decorate(editor_context &context, kit::panel_shell &shell) override;

            void draw_contents(editor_context &context, kit::panel_shell &shell) override;

            /// <summary>
            /// The frame times the plot showed when last drawn.
            /// </summary>
            [[nodiscard]] u32 samples_plotted() const noexcept {
                return mSamplesPlotted;
            }

            /// <summary>
            /// True while Pause holds the plot.
            /// </summary>
            [[nodiscard]] bool paused() const noexcept {
                return mPaused;
            }

            /// <summary>
            /// The sentence-case label of a system phase's row ("Fixed update"); "" past the last phase.
            /// </summary>
            [[nodiscard]] static std::string_view phase_label(u32 phase) noexcept;
    };
}
