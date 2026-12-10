#include "renderer/timer_ring.h"
#include "conjure/renderer/log_category.h"

#include "conjure/core/log.h"

using namespace conjure;
using namespace conjure::renderer;

timer_ring::timer_ring(nvrhi::IDevice &device) :
    mDevice(device) {
    // The handle vectors are sized once so growing the slots later never reallocates; the queries
    // themselves are created by begin() for all slots at once, so a frame that needs more than any
    // frame before it pays for the frames after it as well and a steady pass count pays nothing.
    for (frame_queries &frame : mFrames) {
        frame.queries.reserve(MAX_QUERIES_PER_FRAME);
        frame.names.reserve(MAX_QUERIES_PER_FRAME);
        frame.targets.reserve(MAX_QUERIES_PER_FRAME);
    }
}

timer_ring::~timer_ring() {}

usize timer_ring::query_count() const noexcept {
    usize count = 0;
    for (const frame_queries &frame : mFrames) {
        count += frame.queries.size();
    }
    return count;
}

namespace {
    /// <summary>
    /// Adds 'target' to 'targets' unless it is there; false when it is not there and there is no room left.
    /// </summary>
    template <usize Capacity>
    bool add_once(core::small_vector<render_target_id, Capacity> &targets, render_target_id target) noexcept {
        for (const render_target_id &held : targets) {
            if (held == target) {
                return true;
            }
        }
        if (targets.size() >= targets.INLINE_CAPACITY) {
            return false;
        }
        targets.push_back(target);
        return true;
    }
}

void timer_ring::begin_frame() {
    mCurrent = (mCurrent + 1) % FRAME_COUNT;
    frame_queries &frame = mFrames[mCurrent];
    mResolved.clear();
    mIncomplete.clear();
    mIncompleteOverflow = frame.untimedOverflow;
    for (const render_target_id &target : frame.untimed) {
        mIncompleteOverflow = !add_once(mIncomplete, target) || mIncompleteOverflow;
    }
    frame.untimed.clear();
    frame.untimedOverflow = false;
    if (frame.pending) {
        for (usize index = 0; index < frame.used; ++index) {
            nvrhi::ITimerQuery *query = frame.queries[index].Get();
            if (query == nullptr || !mDevice.pollTimerQuery(query)) {
                // Not ready a whole ring of frames on (or never made): its view's time would be a partial sum. The
                // query is reset all the same (code sweep A6-1): this slot begins it again in this frame, and NVRHI's
                // Vulkan backend asserts that a query is not begun while it is still started.
                if (query != nullptr) {
                    mDevice.resetTimerQuery(query);
                }
                mIncompleteOverflow = !add_once(mIncomplete, frame.targets[index]) || mIncompleteOverflow;
                continue;
            }
            pass_timing timing = {};
            timing.name = frame.names[index];
            timing.gpuMilliseconds = mDevice.getTimerQueryTime(query) * 1000.0f;
            timing.target = frame.targets[index];
            if (mResolved.size() < mResolved.INLINE_CAPACITY) {
                mResolved.push_back(timing);
            }
            mDevice.resetTimerQuery(query);
        }
    }
    frame.used = 0;
    frame.pending = false;
    mOpen = false;
}

void timer_ring::begin(nvrhi::ICommandList &commandList, const char *name) {
    frame_queries &frame = mFrames[mCurrent];
    if (mOpen) {
        return;
    }
    if (frame.used >= MAX_QUERIES_PER_FRAME) {
        note_untimed();
        return;
    }
    if (frame.queries.size() <= frame.used && !mDeviceRefused) {
        // No frame needed this many queries before: give every slot one more, so the frames that
        // follow (the other slots) find theirs and create nothing.
        const usize needed = frame.used + 1;
        for (frame_queries &slot : mFrames) {
            while (slot.queries.size() < needed) {
                nvrhi::TimerQueryHandle query = mDevice.createTimerQuery();
                if (query == nullptr) {
                    mDeviceRefused = true;
                    CONJURE_LOG_WARN(
                      LOG_RENDERER,
                      "timer_ring: the device refused timer query {} of {} per frame; passes beyond {} go "
                      "untimed (the device's timer-query budget is shared by every renderer on it)",
                      slot.queries.size() + 1,
                      MAX_QUERIES_PER_FRAME,
                      slot.queries.size()
                    );
                    break;
                }
                slot.queries.push_back(std::move(query));
                slot.names.push_back("");
                slot.targets.push_back(render_target_id());
            }
            if (mDeviceRefused) {
                break;
            }
        }
    }
    if (frame.queries.size() <= frame.used) {
        // The device refused this query; the pass goes untimed.
        note_untimed();
        return;
    }
    frame.names[frame.used] = name;
    frame.targets[frame.used] = mTarget;
    commandList.beginTimerQuery(frame.queries[frame.used].Get());
    mOpen = true;
}

void timer_ring::note_untimed() noexcept {
    frame_queries &frame = mFrames[mCurrent];
    frame.untimedOverflow = !add_once(frame.untimed, mTarget) || frame.untimedOverflow;
}

void timer_ring::resolve_views(std::span<view_stats> views, bool measured) const noexcept {
    resolve_view_gpu(views, resolved(), incomplete(), is_every_incomplete_named(), measured);
}

void conjure::renderer::resolve_view_gpu(
  std::span<view_stats> views,
  std::span<const pass_timing> timings,
  std::span<const render_target_id> incomplete,
  bool everyIncompleteNamed,
  bool measured
) noexcept {
    for (view_stats &view : views) {
        f32 sum = 0.0f;
        bool named = false;
        for (const pass_timing &timing : timings) {
            if (timing.target == view.target) {
                sum += timing.gpuMilliseconds;
                named = true;
            }
        }
        bool partial = !everyIncompleteNamed;
        for (const render_target_id &target : incomplete) {
            partial = partial || target == view.target;
        }
        view.gpuTimed = measured && named && !partial;
        view.gpuMilliseconds = view.gpuTimed ? sum : 0.0f;
    }
}

void timer_ring::end(nvrhi::ICommandList &commandList) {
    frame_queries &frame = mFrames[mCurrent];
    if (!mOpen) {
        return;
    }
    commandList.endTimerQuery(frame.queries[frame.used].Get());
    ++frame.used;
    frame.pending = true;
    mOpen = false;
}
