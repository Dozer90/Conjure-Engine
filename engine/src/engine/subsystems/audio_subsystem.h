#pragma once

#include "engine/engine_services.h"

#include "conjure/engine/engine_subsystem.h"

#include "conjure/core/platform_detect.h"
#include "conjure/core/result.h"
#include "conjure/core/string_id.h"
#include "conjure/core/types.h"

#if defined(CONJURE_WITH_AUDIO) && CONJURE_WITH_AUDIO

#include "conjure/assets/asset_types.h"
#include "conjure/audio/audio_engine.h"
#include "conjure/audio/components.h"
#include "conjure/audio/spatialisation.h"
#include "conjure/core/containers/flat_hash_map.h"
#include "conjure/core/math.h"
#include "conjure/ecs/entity.h"
#include "conjure/ecs/observer.h"
#include "conjure/ecs/system.h"

#include <optional>
#include <string_view>
#include <vector>

// Startup step 11 (docs/design/06_engine_loop.md 3.4, 09 R50/R52): the audio engine (miniaudio or null; a
// device failure falls back to null with a WARN inside the engine) mapped one-to-one from
// engine::audio_config, the audio component types registered into the ECS (even when audio is disabled, so
// scenes with sources still load) and the clip asset type. Owns two systems:
//   engine.audio_sync (SYNC, MAIN_THREAD | RUNS_WHILE_PAUSED): consumes playbackRequest, starts playOnStart
//     sources once, mirrors authored fields, drawn positions and velocities into the voices, writes isPlaying and the
//     listener. While engine_context::audioStartsHeld is set (the editor, whenever the game is not running),
//     playOnStart and PLAY requests wait;
//   engine.audio_finish_one_shots (FRAME_END, MAIN_THREAD): releases the voices that ended this frame,
//     clears isPlaying and destroys the entities of oneShot sources, including those whose voices were stolen.
//
// Voice ownership (code sweep F144). A component voice is retained: the audio engine keeps it until
// audio_engine::release, so the subsystem is what gives it back. It records which voice each entity owns
// and releases it when the voice ends, when a PLAY request replaces it and, through a REMOVED observer on
// audio_source, when the component or its entity goes (scene unload and the editor's play.stop restore
// included), so a destroyed emitter stops sounding and the voice table never fills up. The record, not the
// component, is the truth: source_handle is plain bytes that a duplicated entity or a restored snapshot
// carries along, and a component whose handle names a voice its entity does not own is a copy. Such a
// component starts over as a fresh one (its own voice, playOnStart applies) and never touches the
// original's voice.
//
// Switched off. A source or a listener is on when its component is (component_flags::SWITCHABLE) and its
// entity too (neither scene.disabled nor scene.inactive). A source that is off makes no sound and holds no
// voice, and a request to play it is dropped, with one WARN until it is on again. Switched on it is a fresh
// component: playOnStart applies again, from the beginning of the clip. A component that is switched takes
// effect at once, an entity at the next sync, which sees only what is off by then: one that went off and on
// in between plays on. The first listener that is on hears. When the world has listeners and none of them is
// on, nothing is heard, whatever plays: the listener's gain, which every voice is multiplied by, is 0 until
// one is on or the last one is gone. A world without a listener keeps the state that was set last, as
// audio_engine does.

namespace conjure::scene {
    struct render_world_transform;
}

namespace conjure::engine {

    struct audio_sync_stats {
        u32 voicesStarted = 0;
        u32 requestsHandled = 0;
        u32 oneShotsFinished = 0;
        u32 positionsPushed = 0;
        bool listenerSeen = false;          // a listener that is on set the state of the engine's one
    };

    class audio_subsystem final : public engine_subsystem {
        public:
            static constexpr std::string_view SYSTEM_SYNC = "engine.audio_sync";
            static constexpr std::string_view SYSTEM_FINISH_ONE_SHOTS = "engine.audio_finish_one_shots";

        private:
            /// <summary>
            /// Which WARN about a dropped PLAY is out for an entity: each until what it names is on again.
            /// </summary>
            struct told_off {
                bool source = false;
                bool entity = false;      // itself, or a parent of it
            };

            // One sample per owned voice, so a new occupant of a voice slot never inherits its motion.
            struct motion_sample {
                math::vec3 position = math::vec3(0.0f);
                math::vec3 velocity = math::vec3(0.0f);
                bool valid = false;
                bool advancing = false;

                void update(math::vec3 drawn, f32 delta) noexcept;
            };

            struct owned_voice {
                audio::voice_id id = {};
                motion_sample motion = {};
            };

            struct waiting_play {
                assets::asset_id clip = {};
                bool paused = false;
            };

            engine_services *mServices = nullptr;
            const engine_context *mContext = nullptr;       // from startup to shutdown: audioStartsHeld and time
            audio_sync_stats mStats = {};
            std::vector<audio::voice_transform> mPositions = {};
            core::flat_hash_map<ecs::entity, owned_voice> mVoices = {};
            core::flat_hash_map<ecs::entity, waiting_play> mWaiting = {};       // Play while a clip loads
            core::flat_hash_set<ecs::entity> mStolenOneShots = {};             // until the next running FRAME_END
            core::flat_hash_map<ecs::entity, told_off> mToldOff = {};          // has the entities something is told of
            std::vector<ecs::observer_id> mObservers = {};                     // on the world, until shutdown
            // The engine's listener from before the silence, while there are listeners and none of them is on.
            std::optional<audio::listener_state> mBeforeSilence = {};
            ecs::entity mListenerEntity = {};
            motion_sample mListenerMotion = {};
            bool mSilenceTold = false;                      // the WARN about it is out
            bool mEnabled = false;

        public:
            explicit audio_subsystem(engine_services &services);
            ~audio_subsystem() override;

        public:
            [[nodiscard]] std::string_view name() const noexcept override;
            [[nodiscard]] core::result<void> startup(engine_context &context) override;
            [[nodiscard]] core::result<void> register_systems(
              ecs::scheduler &scheduler,
              engine_context &context
            ) override;
            void begin_frame(engine_context &context) override;
            void end_frame(engine_context &context) override;
            void shutdown(engine_context &context) override;

            /// <summary>
            /// Counters of the last frame's sync pass (tests, debug overlay).
            /// </summary>
            [[nodiscard]] const audio_sync_stats &stats() const noexcept {
                return mStats;
            }

            /// <summary>
            /// Voices the subsystem currently holds for audio_source components: one per entity whose source
            /// has started and not yet ended. Everything else in the engine's voice table was played directly.
            /// </summary>
            [[nodiscard]] u32 owned_voice_count() const noexcept {
                return static_cast<u32>(mVoices.size());
            }

            /// <summary>
            /// audio::audio_settings built from the engine configuration (R52): NULL_DEVICE maps to
            /// NULL_BACKEND, headless always picks the null backend, groups keep their parent names.
            /// </summary>
            [[nodiscard]] static audio::audio_settings make_audio_settings(
              const engine_config &config,
              core::jobs::job_system *jobs
            );

        private:
            void sync(ecs::system_context &context);

            /// <summary>
            /// Gives the engine's listener the state of the first listener component that is on, or silences it
            /// (see the note on switched off components above). 'held' is engine_context::audioStartsHeld.
            /// </summary>
            void sync_listener(ecs::system_context &context, bool held, f32 delta);

            /// <summary>
            /// One source that is on: takes its request, starts it and mirrors its fields and position into its
            /// voice.
            /// </summary>
            void sync_source(
              ecs::entity entity,
              audio::audio_source &source,
              const scene::render_world_transform *transform,
              bool held,
              f32 delta
            );

            /// <summary>
            /// One source that is off: gives back its voice, drops its request (WARN for the first dropped PLAY,
            /// which says whether the component or 'entityOff' the entity is) and leaves it as a component that
            /// has never played.
            /// </summary>
            void rest_source(ecs::entity entity, audio::audio_source &source, bool entityOff);
            void finish_one_shots(ecs::system_context &context);
            void start_voice(ecs::entity entity, audio::audio_source &source);

            /// <summary>
            /// Resets a component whose handle does not name the voice its entity owns (a copy, a restored
            /// snapshot, an overwritten component) to a fresh one, and gives back a voice the entity owns
            /// that the component no longer names.
            /// </summary>
            void adopt_or_reset(ecs::entity entity, audio::audio_source &source);

            /// <summary>
            /// Releases the voice the entity owns, if any, and forgets it. Safe inside an ECS observer: it
            /// touches the audio engine and this subsystem only.
            /// </summary>
            void release_voice_of(ecs::entity entity);
            [[nodiscard]] audio::group_id group_of(const audio::audio_source &source) const noexcept;
    };
}

#endif
