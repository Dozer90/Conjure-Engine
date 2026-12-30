#include "renderer/exposure_math.h"

#include "conjure/core/assert.h"

#include <algorithm>
#include <cmath>

using namespace conjure;

namespace conjure::renderer::exposure {

    u32 histories::find(u64 camera, render_target_id target) const noexcept {
        // Before the first local effect the same camera may have drawn into this target from
        // several queue positions. Its most recent slot wins.
        u32 found = MAX_VIEWS;
        u64 newest = 0;
        for (u32 i = 0; i < MAX_VIEWS; ++i) {
            const auto &slot = mEntries[i];
            if (slot.used > newest && slot.camera == camera && slot.target == target) {
                newest = slot.used;
                found = i;
            }
        }
        return found;
    }

    void histories::remember(
      u32 index,
      u64 frame,
      u64 camera,
      render_target_id target,
      std::optional<f32> manual
    ) noexcept {
        // Before the first volume appears the original slot is authoritative, even after a reorder.
        mEntries[index] = entry{camera, target, frame, manual ? 0 : frame, manual};
    }

    void histories::retire_empty_history() noexcept {
        if (std::none_of(mEntries.begin(), mEntries.end(), [](const entry &slot) { return slot.used != 0; })) {
            mLocal = false;
        }
    }

    void histories::forget(u64 camera) noexcept {
        for (auto &slot : mEntries) {
            if (slot.camera == camera) {
                slot = {};
            }
        }
        retire_empty_history();
    }

    void histories::forget(render_target_id target) noexcept {
        for (auto &slot : mEntries) {
            if (slot.target == target) {
                slot = {};
            }
        }
        retire_empty_history();
    }

    void histories::reserve(u64 frame, u64 camera, render_target_id target) noexcept {
        const u32 index = find(camera, target);
        if (index != MAX_VIEWS) {
            mEntries[index].used = frame;
        }
    }

    history_step histories::select(
      u64 frame,
      u64 camera,
      render_target_id target,
      std::optional<f32> manual
    ) noexcept {
        u32 index = find(camera, target);
        if (index == MAX_VIEWS) {
            index = 0;
            for (u32 i = 1; i < MAX_VIEWS; ++i) {
                if (mEntries[i].used < mEntries[index].used) {
                    index = i;
                }
            }
            CONJURE_ASSERT(mEntries[index].used < frame, "more histories than prepared views");
            mEntries[index] = entry{.camera = camera, .target = target};
        }
        auto &slot = mEntries[index];
        slot.used = frame;
        history_step step = {.slot = index};
        if (manual) {
            slot.manual = manual;
        } else if (slot.metered != frame) {
            step.advance = true;
            step.reset = slot.metered == 0 || slot.manual.has_value();
            step.seed = slot.manual;
            slot.manual.reset();
            slot.metered = frame;
        }
        return step;
    }
}

f32 conjure::renderer::exposure::ev100_from_luminance(f32 luminance) noexcept {
    return std::log2(std::max(luminance, 1.0e-6f) * 100.0f / 12.5f);
}

f32 conjure::renderer::exposure::luminance_from_ev100(f32 ev100) noexcept {
    return std::exp2(ev100) * 12.5f / 100.0f;
}

f32 conjure::renderer::exposure::exposure_from_ev100(f32 ev100) noexcept {
    return 1.0f / (1.2f * std::exp2(ev100));
}

f32 conjure::renderer::exposure::adapt_ev100(
  f32 previousEv100,
  f32 targetEv100,
  f32 deltaSeconds,
  f32 speedUp,
  f32 speedDown
) noexcept {
    const f32 speed = targetEv100 > previousEv100 ? speedUp : speedDown;
    const f32 blend = 1.0f - std::exp(-std::max(deltaSeconds, 0.0f) * std::max(speed, 0.0f));
    return previousEv100 + (targetEv100 - previousEv100) * blend;
}
