#pragma once

#include "conjure/renderer/gpu_ids.h"
#include "conjure/renderer/limits.h"

#include "conjure/core/types.h"

#include <array>
#include <optional>

// The exposure formulas the GPU passes implement (docs/design/02_renderer.md R11, 3.8), kept here so
// tests/renderer/test_exposure_math.cpp can pin them and the CPU manual-exposure path shares them.

namespace conjure::renderer::exposure {

    /// <summary>
    /// Which persistent exposure buffer a view reads. Only the first metering view of this camera
    /// and destination in a frame advances it. A new occupant starts empty unless it was manual.
    /// </summary>
    struct history_step {
        u32 slot = 0;
        bool advance = false;
        bool reset = false;
        std::optional<f32> seed = std::nullopt;
    };

    /// <summary>
    /// The MAX_VIEWS existing buffers, independent of submission order. Pin all returning pairs first
    /// so a newcomer can evict only an absent pair, least recently used first. Frame numbers start at 1.
    /// </summary>
    class histories {
        private:
            struct entry {
                u64 camera = 0;
                render_target_id target = {};
                u64 used = 0;
                u64 metered = 0;
                std::optional<f32> manual = std::nullopt;
            };
            std::array<entry, MAX_VIEWS> mEntries = {};
            bool mLocal = false;

            [[nodiscard]] u32 find(u64 camera, render_target_id target) const noexcept;
            void retire_empty_history() noexcept;

        public:
            // Once a volume has affected a view, keep tracking its live history even when
            // the last volume is switched off. That too can be a manual-to-automatic transition.
            void enable_local() noexcept {
                mLocal = true;
            }

            [[nodiscard]] bool local() const noexcept {
                return mLocal;
            }

            void remember(
              u32 index,
              u64 frame,
              u64 camera,
              render_target_id target,
              std::optional<f32> manual
            ) noexcept;
            void forget(u64 camera) noexcept;
            void forget(render_target_id target) noexcept;
            void reserve(u64 frame, u64 camera, render_target_id target) noexcept;
            [[nodiscard]] history_step select(
              u64 frame,
              u64 camera,
              render_target_id target,
              std::optional<f32> manual
            ) noexcept;
    };

    /// <summary>
    /// EV100 of an average scene luminance (candela per square metre): log2(L * 100 / 12.5).
    /// </summary>
    [[nodiscard]] f32 ev100_from_luminance(f32 luminance) noexcept;

    /// <summary>
    /// Inverse of ev100_from_luminance.
    /// </summary>
    [[nodiscard]] f32 luminance_from_ev100(f32 ev100) noexcept;

    /// <summary>
    /// The exposure multiplier of an EV100: 1 / (1.2 * 2^EV100).
    /// </summary>
    [[nodiscard]] f32 exposure_from_ev100(f32 ev100) noexcept;

    /// <summary>
    /// One adaptation step: lerp(previous, target, 1 - exp(-dt * speed)) with the up speed when the
    /// target is brighter (larger EV) and the down speed otherwise.
    /// </summary>
    [[nodiscard]] f32 adapt_ev100(
      f32 previousEv100,
      f32 targetEv100,
      f32 deltaSeconds,
      f32 speedUp,
      f32 speedDown
    ) noexcept;
}
