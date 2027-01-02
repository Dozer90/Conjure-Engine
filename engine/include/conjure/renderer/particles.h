#pragma once

#include "conjure/renderer/components.h"
#include "conjure/renderer/render_scene.h"

#include "conjure/core/api.h"
#include "conjure/core/math.h"
#include "conjure/core/random.h"
#include "conjure/core/string_id.h"
#include "conjure/core/types.h"
#include "conjure/core/uuid.h"

#include <memory>
#include <span>
#include <vector>

namespace conjure::renderer {

    inline constexpr u32 MAX_WORLD_PARTICLES = 16384;

    /// <summary>Maximum travel plus billboard extent from a stationary emitter, for automatic view fitting.</summary>
    [[nodiscard]] CONJURE_API f32 particle_reach(const particle_emitter_component &settings) noexcept;

    /// <summary>One script burst, anchored where the game made the request.</summary>
    struct particle_request {
        math::transform pose = {};
        u32 count = 0;
    };

    /// <summary>
    /// Share one picture budget across the emitters in a world. Live particles go first. Expiring
    /// tails and missed Burst or Emit flashes fill any remaining places in order of birth.
    /// </summary>
    class CONJURE_API particle_history {
        private:
            friend class particle_simulation;

            struct extra {
                u64 birth = 0;
                particle sample = {};
            };

            std::vector<extra> mExtras = {};
            u64 mNext = 0;
            u64 mLatest = 0;
            u64 mPresented = 0;
            u64 mFirstUnseen = 0;
            f32 mLag = 0.0f;
            bool mStepped = false;
            bool mPresenting = false;

        public:
            /// <summary>Start a fixed tick. Only running games taking pictures keep missed flashes.</summary>
            void begin_step(bool presenting) noexcept;

            /// <summary>Begin extraction at the chosen interpolation lag, before appending any sprays.</summary>
            void begin_picture(f32 lag) noexcept;

            /// <summary>Append the extras that fit, silently discarding the rest.</summary>
            void finish_picture(render_scene &scene);
    };

    /// <summary>
    /// One transient spray, shared by game simulation and editor preview. Advance all emitters in a world
    /// before assigning the freed slots. Each admitted birth consumes four draws from its emitter alone.
    /// </summary>
    class CONJURE_API particle_simulation {
        private:
            struct mote {
                math::vec3 position = math::vec3(0.0f);
                math::vec3 velocity = math::vec3(0.0f);
                f32 lifetime = 0.0f;
                f32 age = 0.0f;
                math::vec3 origin = math::vec3(0.0f);
                u64 birth = 0;
                bool flash = false;
            };

            particle_history *mHistory = nullptr;

            particle_emitter_component mSettings = {};
            std::vector<mote> mSamples = {};    // also keeps the tail visible between fixed poses
            u32 mAlive = 0;
            std::unique_ptr<core::random::engine> mRandom = {};
            f64 mFraction = 0.0;
            f64 mBurstTime = 0.0;
            f64 mQuiet = 0.0;
            math::transform mPrevious = {};
            f32 mStep = 0.0f;
            u32 mBurst = 0;
            u32 mRate = 0;
            bool mHasPose = false;
            bool mFull = false;
            u64 mDropped = 0;
            bool mStarted = false;

        public:
            particle_simulation();

            /// <summary>Use this world's picture history for the lifetime of the emitter.</summary>
            explicit particle_simulation(particle_history &history);
            ~particle_simulation();

            particle_simulation(const particle_simulation &) = delete;
            particle_simulation &operator=(const particle_simulation &) = delete;

        public:
            /// <summary>Integrate one fixed tick and retire expired particles before any births.</summary>
            void advance(const particle_emitter_component &settings, f32 seconds);

            /// <summary>Local demand for calls and bursts, then for continuous emission.</summary>
            [[nodiscard]] u32 wanted(u32 requested, bool continuous) const noexcept;

            /// <summary>
            /// Save this tick's pose. Admit requests first, then bursts, then births along the path. The warning about
            /// a full emitter names it with 'name' and leads to 'object', its scene id.
            /// </summary>
            void emit(
              const math::transform &origin,
              u32 available,
              u32 requested,
              u32 owner,
              std::span<const particle_request> calls = {},
              core::string_id name = {},
              bool repeatingPreview = false,
              const core::uuid &object = {}
            );

            /// <summary>Number of particles still alive, including births on this tick.</summary>
            [[nodiscard]] u32 count() const noexcept;

            /// <summary>Births discarded since this emitter started, saturated at the counter limit.</summary>
            [[nodiscard]] u64 dropped() const noexcept;

            /// <summary>Append the current picture and return its bounds including each quad's radius.</summary>
            math::aabb append(
              std::vector<particle> &output,
              gpu_texture_id texture,
              u32 textureKey,
              const particle_emitter_component *look = nullptr,
              f32 lag = 0.0f
            ) const;

            /// <summary>Repeat a finished one-shot preview without repeating an overflow warning.</summary>
            void rewind() noexcept;
    };

}
