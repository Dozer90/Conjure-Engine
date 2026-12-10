#pragma once

#include "renderer/frame_resources.h"

#include "conjure/renderer/renderer.h"

#include "conjure/core/types.h"

#include <nvrhi/nvrhi.h>

#include <array>
#include <span>
#include <vector>

// GPU timer queries per pass (docs/design/02_renderer.md 3.1 step 1, 4.2 render_stats::passTimings).
// A ring of MAX_FRAMES_IN_FLIGHT frames: the queries of frame N are resolved when frame
// N + MAX_FRAMES_IN_FLIGHT begins. renderer::render calls begin_frame only for a frame it submits, right after
// waiting for the frame that slot last held (code sweep A6-1, A6-2), so every command list of
// frame N has left the GPU and a query is ready when it is read. A ring shorter than
// MAX_FRAMES_IN_FLIGHT reads frame N while its command lists can still be in flight, so its queries can be
// unready and the views they time lose their GPU time. A query found not ready is reset before its slot begins
// it again (NVRHI's Vulkan backend asserts that a started query is not begun). Enabled only in Development and
// Debug builds on devices that report timer queries (the null device reports them and returns 0, which
// keeps this path covered headless). Queries are created for every slot together the first time a frame
// needs one more than any frame before it, so a steady pass count creates none after its first frame and
// an idle ring holds none: the device's timer-query budget (NVRHI's default is 256) is shared by every
// renderer on it. A pass can go untimed (past MAX_QUERIES_PER_FRAME, a query the device refused, one not
// ready when its frame comes round): the ring names the targets that had one, so a view's GPU time is
// never a partial sum, and the other views keep theirs (resolve_view_gpu).

namespace conjure::renderer {

    class timer_ring {
        public:
            static constexpr usize FRAME_COUNT = MAX_FRAMES_IN_FLIGHT;
            static constexpr usize MAX_QUERIES_PER_FRAME = 48;    // passes timed per frame, the rest untimed

        private:
            struct frame_queries {
                std::vector<nvrhi::TimerQueryHandle> queries = {};
                std::vector<const char *> names = {};
                std::vector<render_target_id> targets = {};        // the view target each query timed
                core::small_vector<render_target_id, MAX_QUERIES_PER_FRAME> untimed = {};   // targets of passes
                                                                                            // begin() left untimed
                usize used = 0;
                bool pending = false;
                bool untimedOverflow = false;   // more targets went untimed than 'untimed' holds
            };

            nvrhi::IDevice &mDevice;    // set by the only constructor; outlives the ring
            std::array<frame_queries, FRAME_COUNT> mFrames = {};
            usize mCurrent = 0;
            bool mOpen = false;
            bool mDeviceRefused = false;    // createTimerQuery returned nullptr once; warned, no retry
            render_target_id mTarget = {};  // the target of the view whose passes begin() times now
            core::small_vector<pass_timing, 48> mResolved = {};
            // The targets of the resolved frame with a pass that went untimed, and whether more did than it holds.
            core::small_vector<render_target_id, MAX_QUERIES_PER_FRAME> mIncomplete = {};
            bool mIncompleteOverflow = false;

        public:
            explicit timer_ring(nvrhi::IDevice &device);
            ~timer_ring();

            timer_ring(const timer_ring &) = delete;
            timer_ring &operator=(const timer_ring &) = delete;

        public:
            /// <summary>
            /// Resolves the oldest frame's queries into resolved() and makes its slot current; a query that is not
            /// ready is reset and its target counted in incomplete(). Called once per submitted frame, so a frame
            /// that records nothing never moves the ring.
            /// </summary>
            void begin_frame();

            /// <summary>
            /// The target of the view whose passes the next begin() calls time (invalid: the swapchain): each
            /// resolved pass_timing names it, so a view's GPU time can be told from the frame's.
            /// </summary>
            void set_target(render_target_id target) noexcept {
                mTarget = target;
            }

            /// <summary>
            /// Starts a timer for the pass; ignored past MAX_QUERIES_PER_FRAME and for a query the
            /// device refused to create. Creates the pass's query in every slot when no frame before
            /// needed this many.
            /// </summary>
            void begin(nvrhi::ICommandList &commandList, const char *name);

            void end(nvrhi::ICommandList &commandList);

            /// <summary>
            /// Timer queries created so far over the FRAME_COUNT slots (for tests and the module README).
            /// </summary>
            [[nodiscard]] usize query_count() const noexcept;

            /// <summary>
            /// The timings of the frame resolved by the last begin_frame.
            /// </summary>
            [[nodiscard]] std::span<const pass_timing> resolved() const noexcept {
                return mResolved;
            }

            /// <summary>
            /// The targets of the frame resolved by the last begin_frame that had a pass go untimed (begun past
            /// MAX_QUERIES_PER_FRAME or after the device refused a query, or not ready when read), each once.
            /// </summary>
            [[nodiscard]] std::span<const render_target_id> incomplete() const noexcept {
                return mIncomplete;
            }

            /// <summary>
            /// True when every pass of the frame resolved by the last begin_frame was timed: no target is
            /// incomplete(), and no more of them went untimed than incomplete() holds.
            /// </summary>
            [[nodiscard]] bool whole() const noexcept {
                return mIncomplete.empty() && !mIncompleteOverflow;
            }

            /// <summary>
            /// True when incomplete() names every target of the frame resolved by the last begin_frame that had a
            /// pass go untimed (no more of them did than it holds): a view whose target it does not name was timed
            /// whole, whatever the other views' passes did (resolve_view_gpu's 'everyIncompleteNamed').
            /// </summary>
            [[nodiscard]] bool is_every_incomplete_named() const noexcept {
                return !mIncompleteOverflow;
            }

            /// <summary>
            /// Sets each view's GPU time from the frame resolved by the last begin_frame: resolve_view_gpu over
            /// resolved(), incomplete() and is_every_incomplete_named(), timed only where 'measured'
            /// (render_stats::gpuTimed). The renderer resolves its views through this, so a view loses its time only
            /// to a pass of its own that went untimed.
            /// </summary>
            void resolve_views(std::span<view_stats> views, bool measured) const noexcept;

        private:
            /// <summary>
            /// Notes that a pass of the target begin() times now went untimed in the current frame.
            /// </summary>
            void note_untimed() noexcept;
    };

    /// <summary>
    /// Sets each view's GPU time from a frame's resolved pass timings: the sum of the timings of its target, timed
    /// only where 'measured' (a device that measures, render_stats::gpuTimed), at least one timing names the target and
    /// no pass of the target went untimed in that frame ('incomplete', timer_ring::incomplete(); 'everyIncompleteNamed'
    /// false, timer_ring::is_every_incomplete_named(): more targets went untimed than it names, so every target counts
    /// as incomplete). A pass another view left untimed never takes a view's time away. A view left untimed has
    /// gpuMilliseconds 0 and gpuTimed false. Pure.
    /// </summary>
    void resolve_view_gpu(
      std::span<view_stats> views,
      std::span<const pass_timing> timings,
      std::span<const render_target_id> incomplete,
      bool everyIncompleteNamed,
      bool measured
    ) noexcept;
}
