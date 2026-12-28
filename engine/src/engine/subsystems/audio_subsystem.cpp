#include "engine/subsystems/audio_subsystem.h"

#if defined(CONJURE_WITH_AUDIO) && CONJURE_WITH_AUDIO

#include "engine/subsystems/audio_components.h"

#include "conjure/engine/engine_config.h"
#include "conjure/engine/engine_time.h"
#include "conjure/engine/log_category.h"

#include "conjure/assets/asset_database.h"
#include "conjure/audio/audio_types.h"
#include "conjure/audio/clip_asset.h"
#include "conjure/audio/spatialisation.h"
#include "conjure/core/log.h"
#include "conjure/core/math.h"
#include "conjure/ecs/command_buffer.h"
#include "conjure/ecs/component_registry.h"
#include "conjure/ecs/scheduler.h"
#include "conjure/ecs/view.h"
#include "conjure/ecs/world.h"
#include "conjure/scene/components.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <span>
#include <string>
#include <utility>

using namespace conjure;
using namespace conjure::engine;

namespace {

    // Beyond Mach 1 in ordinary air a frame-to-frame jump is more likely a teleport than useful
    // subsonic motion. A game's lower speed of sound for stronger pitch shifts must not lower this cutoff.
    constexpr f32 MAX_DOPPLER_SPEED = audio::DEFAULT_SPEED_OF_SOUND;

    [[nodiscard]] audio::audio_backend_kind to_backend_kind(audio_backend_choice choice, bool headless) noexcept {
        if (headless) {
            return audio::audio_backend_kind::NULL_BACKEND;
        }
        switch (choice) {
            case audio_backend_choice::AUTO:
                return audio::audio_backend_kind::AUTO;
            case audio_backend_choice::MINIAUDIO:
                return audio::audio_backend_kind::MINIAUDIO;
            case audio_backend_choice::NULL_DEVICE:
                break;
        }
        return audio::audio_backend_kind::NULL_BACKEND;
    }

    [[nodiscard]] math::vec3 position_of(const math::mat4 &matrix) noexcept {
        return math::vec3(matrix[3]);
    }

    [[nodiscard]] math::vec3 direction_of(const math::mat4 &matrix, const math::vec3 &local) noexcept {
        const math::vec3 rotated = math::vec3(matrix * math::vec4(local, 0.0f));
        const f32 length = glm::length(rotated);
        return length > 1.0e-6f ? rotated / length : local;
    }

    /// <summary>
    /// How a WARN names an entity: the name it has in its scene, "entity 12" (its index) without one.
    /// </summary>
    [[nodiscard]] std::string name_of(const ecs::world &world, ecs::entity entity) {
        const scene::name *named = world.get<scene::name>(entity);
        if (named == nullptr || named->value.is_null()) {
            return std::format("entity {}", entity.index);
        }
        return named->value.to_string();
    }

    /// <summary>
    /// True for a chunk whose entities are switched off, themselves or by a parent.
    /// </summary>
    [[nodiscard]] bool holds_entities_off(const ecs::chunk_view &chunk, const ecs::component_registry &registry) {
        return chunk.has(registry.id_of<scene::disabled>()) || chunk.has(registry.id_of<scene::inactive>());
    }
}

/*===========================================================================*/
/*===========================================================================*/
// Constructors and destructors

audio_subsystem::audio_subsystem(engine_services &services) :
    mServices(&services) {}

audio_subsystem::~audio_subsystem() {}


/*===========================================================================*/
/*===========================================================================*/
// Public methods

std::string_view audio_subsystem::name() const noexcept {
    return "audio";
}

core::result<void> audio_subsystem::startup(engine_context &context) {
    const engine_config &config = *context.config;
    mContext = &context;
    mStats = {};

    // Components and asset types exist whatever the enabled flag says: a scene with sources still loads.
    constexpr ecs::component_flags SWITCHABLE = ecs::component_flags::SWITCHABLE;
    CONJURE_TRY(mServices->components->register_component<audio::audio_source>(SWITCHABLE, "Audio", "Source"));
    CONJURE_TRY(mServices->components->register_component<audio::audio_listener>(SWITCHABLE, "Audio", "Listener"));
    CONJURE_TRY(audio::register_asset_types(mServices->assetManager->types(), mServices->importers));

    mEnabled = config.audio.enabled;
    if (!mEnabled) {
        CONJURE_LOG_INFO(LOG_ENGINE, "audio: disabled by configuration");
        return core::result<void>::success();
    }

    mServices->audio = std::make_unique<audio::audio_engine>(make_audio_settings(config, &mServices->jobs));
    context.audio = mServices->audio.get();
    CONJURE_LOG_INFO(LOG_ENGINE, "audio: {} backend", audio::to_string(mServices->audio->backend_kind()));
    return core::result<void>::success();
}

core::result<void> audio_subsystem::register_systems(ecs::scheduler &scheduler, engine_context &context) {
    CONJURE_UNUSED(context);
    if (mServices->audio == nullptr) {
        return core::result<void>::success();
    }

    using listener = const audio::audio_listener;
    using drawn_pose = const scene::render_world_transform;
    using source = audio::audio_source;
    using disabled = const scene::disabled;
    using inactive = const scene::inactive;
    ecs::system_desc sync = ecs::make_system<source, listener, drawn_pose, disabled, inactive, const scene::name>(
      core::string_id::intern(SYSTEM_SYNC),
      ecs::system_phase::SYNC,
      [this](ecs::system_context &systemContext) {
          this->sync(systemContext);
      }
    );
    sync.flags = ecs::system_flags::MAIN_THREAD | ecs::system_flags::RUNS_WHILE_PAUSED;
    CONJURE_TRY(scheduler.add_system(std::move(sync)));

    ecs::system_desc finish = ecs::make_system<audio::audio_source>(
      core::string_id::intern(SYSTEM_FINISH_ONE_SHOTS),
      ecs::system_phase::FRAME_END,
      [this](ecs::system_context &systemContext) {
          this->finish_one_shots(systemContext);
      }
    );
    finish.flags = ecs::system_flags::MAIN_THREAD;
    finish.before.push_back(core::string_id::intern("scene.destroy_pending"));
    CONJURE_TRY(scheduler.add_system(std::move(finish)));

    // A source that goes takes its voice with it. REMOVED fires for a removed component, for one that is
    // switched off and for every component of a destroyed entity (world::clear and a scene unload included),
    // before the data is gone. One that is switched off and on again before the next sync has its value still:
    // it starts over like any other that comes on, also when its sound had ended before. REMOVED also says that
    // the source was on until now, so a PLAY that is dropped from here on is worth its WARN.
    if (mObservers.empty() && mServices->world != nullptr) {
        const ecs::component_id sourceId = mServices->components->id_of<audio::audio_source>();
        mObservers.push_back(mServices->world->observe(
          sourceId,
          ecs::component_event::REMOVED,
          [this](ecs::world &world, ecs::entity target, ecs::component_id, ecs::command_buffer &) {
              mStolenOneShots.erase(target);
              mWaiting.erase(target);
              mServices->audio->cancel_source_fade(target.to_u64());
              this->release_voice_of(target);
              if (!mToldOff.empty()) {
                  if (const auto told = mToldOff.find(target); told != mToldOff.end()) {
                      told->second.source = false;
                  }
              }
              if (audio::audio_source *switchedOff = world.get<audio::audio_source>(target); switchedOff != nullptr) {
                  switchedOff->handle = {};
                  switchedOff->isPlaying = false;
              }
          }
        ));
        // A source that is off when its entity is destroyed gets no REMOVED.
        mObservers.push_back(mServices->world->observe_destroyed(
          [this](ecs::world &, ecs::entity target, ecs::command_buffer &) {
              mServices->audio->cancel_source_fade(target.to_u64());
              if (!mToldOff.empty()) {
                  mToldOff.erase(target);
              }
          }
        ));
    }
    return core::result<void>::success();
}

void audio_subsystem::begin_frame(engine_context &context) {
    if (mServices->audio == nullptr) {
        return;
    }
    const f32 delta = context.time != nullptr ? context.time->unscaledDeltaTime : 0.0f;
    mServices->audio->update(delta);
}

void audio_subsystem::end_frame(engine_context &context) {
    CONJURE_UNUSED(context);
    if (mServices->audio != nullptr) {
        mServices->audio->end_frame();
    }
}

void audio_subsystem::shutdown(engine_context &context) {
    // The observer first: it reaches the audio engine, which goes next.
    if (mServices->world != nullptr) {
        for (const ecs::observer_id id : mObservers) {
            mServices->world->unobserve(id);
        }
    }
    mObservers.clear();
    mVoices.clear();
    mWaiting.clear();
    mStolenOneShots.clear();
    mToldOff.clear();
    context.audio = nullptr;
    mContext = nullptr;
    mServices->audio.reset();
    mPositions.clear();
    mBeforeSilence.reset();
    mListenerEntity = {};
    mListenerMotion = {};
    mSilenceTold = false;
    mEnabled = false;
}

audio::audio_settings audio_subsystem::make_audio_settings(const engine_config &config, core::jobs::job_system *jobs) {
    audio::audio_settings settings = {};
    settings.backend = to_backend_kind(config.audio.backend, config.headless);
    settings.sampleRate = config.audio.sampleRate;
    settings.deviceName = config.audio.deviceName;
    settings.masterGain = config.audio.masterGain;
    settings.dopplerFactor = config.audio.dopplerFactor;
    settings.speedOfSound = config.audio.speedOfSound;
    settings.jobs = jobs;
    for (const audio_group_setting &group : config.audio.groups) {
        audio::group_desc desc = {};
        desc.name = core::string_id::intern(group.name);
        if (!group.parent.empty()) {
            desc.parentName = core::string_id::intern(group.parent);
        }
        desc.gain = group.gain;
        settings.groups.push_back(desc);
    }
    return settings;
}


/*===========================================================================*/
/*===========================================================================*/
// Private methods

void audio_subsystem::motion_sample::update(math::vec3 drawn, f32 delta) noexcept {
    // Pan and distance still follow the drawn pose while paused. Hold velocity for Doppler
    // and rebase on the first running frame so it never measures the whole pause as one step.
    const bool running = std::isfinite(delta) && delta > 0.0f;
    if (!running && valid) {
        position = drawn;
        advancing = false;
        return;
    }
    velocity = math::vec3(0.0f);
    if (running && advancing) {
        const math::vec3 measured = (drawn - position) / delta;
        if (glm::dot(measured, measured) <= MAX_DOPPLER_SPEED * MAX_DOPPLER_SPEED) {
            velocity = measured;
        }
    }
    position = drawn;
    valid = true;
    advancing = running;
}

void audio_subsystem::sync(ecs::system_context &context) {
    audio::audio_engine &engine = *mServices->audio;
    mStats.voicesStarted = 0;
    mStats.requestsHandled = 0;
    mStats.positionsPushed = 0;
    mStats.listenerSeen = false;
    mPositions.clear();
    // The editor holds the starts back while it edits a scene or pauses the game; what is edited then still reaches
    // the voices. The flag, not the frame, decides: a play.stop that arrives inside a frame ends the game after that
    // frame has simulated.
    const bool held = mContext != nullptr && mContext->audioStartsHeld;
    const bool running = !held && mContext != nullptr && mContext->time != nullptr
      && mContext->time->simulatedThisFrame && !engine.is_paused();
    const f32 delta = running ? context.delta_time() : 0.0f;

    // Before the sources, so that a sound which starts in this pass starts with the gain of this frame's listener.
    sync_listener(context, held, delta);

    const ecs::component_id sourceId = mServices->components->id_of<audio::audio_source>();
    context.view<audio::audio_source, ecs::maybe<const scene::render_world_transform>>()
      .including_off()
      .for_each_chunk([&](ecs::chunk_view &chunk) {
          const bool entitiesOff = holds_entities_off(chunk, *mServices->components);
          const bool counts = chunk.is_enabled(sourceId) && !entitiesOff;
          const std::span<const ecs::entity> entities = chunk.entities();
          const std::span<audio::audio_source> sources = chunk.get<audio::audio_source>();
          const std::span<const scene::render_world_transform> transforms =
            chunk.get_optional<const scene::render_world_transform>();
          for (usize row = 0; row < sources.size(); ++row) {
              if (!entitiesOff && !mToldOff.empty()) {
                  if (const auto told = mToldOff.find(entities[row]); told != mToldOff.end()) {
                      told->second.entity = false;
                  }
              }
              if (counts) {
                  const auto *transform = transforms.empty() ? nullptr : &transforms[row];
                  sync_source(entities[row], sources[row], transform, held, delta);
              } else {
                  rest_source(entities[row], sources[row], entitiesOff);
              }
          }
      });

    if (!mPositions.empty()) {
        engine.set_positions(mPositions);
        mStats.positionsPushed = static_cast<u32>(mPositions.size());
    }
}

void audio_subsystem::sync_listener(ecs::system_context &context, bool held, f32 delta) {
    audio::audio_engine &engine = *mServices->audio;
    const ecs::component_id listenerId = mServices->components->id_of<audio::audio_listener>();
    bool anyHeld = false;
    context.view<const audio::audio_listener, ecs::maybe<const scene::render_world_transform>>()
      .including_off()
      .for_each_chunk([&](ecs::chunk_view &chunk) {
          const std::span<const audio::audio_listener> listeners = chunk.get<const audio::audio_listener>();
          anyHeld = anyHeld || !listeners.empty();
          const bool counts = chunk.is_enabled(listenerId) && !holds_entities_off(chunk, *mServices->components);
          if (mStats.listenerSeen || !counts || listeners.empty()) {
              return;
          }
          const std::span<const scene::render_world_transform> transforms =
            chunk.get_optional<const scene::render_world_transform>();
          const ecs::entity entity = chunk.entities().front();
          if (entity != mListenerEntity || transforms.empty()) {
              mListenerMotion = {};
          }
          mListenerEntity = entity;
          audio::listener_state state = {};
          state.gain = listeners.front().gain;
          if (!transforms.empty()) {
              const math::mat4 &matrix = transforms.front().matrix;
              mListenerMotion.update(position_of(matrix), delta);
              state.position = mListenerMotion.position;
              state.velocity = mListenerMotion.velocity;
              state.forward = direction_of(matrix, math::vec3(0.0f, 0.0f, -1.0f));
              state.up = direction_of(matrix, math::vec3(0.0f, 1.0f, 0.0f));
          }
          engine.set_listener(state);
          mStats.listenerSeen = true;
      });

    if (!mStats.listenerSeen && !mListenerEntity.is_null()) {
        // The fallback keeps the last pose, but a listener that has gone cannot keep moving forever.
        audio::listener_state stationary = engine.listener();
        stationary.velocity = math::vec3(0.0f);
        engine.set_listener(stationary);
        mListenerEntity = {};
        mListenerMotion = {};
    }
    if (mStats.listenerSeen || !anyHeld) {
        // The last listener is gone: what was heard before the silence is heard again.
        if (!mStats.listenerSeen && mBeforeSilence.has_value()) {
            engine.set_listener(*mBeforeSilence);
        }
        mBeforeSilence.reset();
        mSilenceTold = false;
        return;
    }
    if (!mBeforeSilence.has_value()) {
        mBeforeSilence = engine.listener();
        audio::listener_state silent = *mBeforeSilence;
        silent.gain = 0.0f;
        engine.set_listener(silent);
    }
    // It is said to whoever runs the game, once: not while the editor only edits the scene, and once more in the
    // next run. The editor holds the starts back in a paused game too, whose sound it has paused.
    if (held) {
        mSilenceTold = mSilenceTold && engine.is_paused();
        return;
    }
    if (!mSilenceTold) {
        CONJURE_LOG_WARN(
          LOG_ENGINE,
          "audio: every audio_listener of the scene is switched off or on an entity that is off, so nothing is heard "
          "until one is on"
        );
        mSilenceTold = true;
    }
}

void audio_subsystem::sync_source(
  ecs::entity entity,
  audio::audio_source &source,
  const scene::render_world_transform *transform,
  bool held,
  f32 delta
) {
    audio::audio_engine &engine = *mServices->audio;
    adopt_or_reset(entity, source);
    const bool waits = held && source.playbackRequest == audio::audio_playback_request::PLAY;
    bool valid = engine.is_valid(source.handle.voice);
    if (!valid && source.handle.voice.is_valid()) {
        // The engine let the voice go by itself (it was stolen for a more important one): the state
        // catches up and the record is dropped. FLAG_STARTED_ONCE stays, so playOnStart does not
        // start it again.
        mVoices.erase(entity);
        source.handle.voice = {};
        // A stolen voice has already lost its slot. Remember its owner even if the mixer's
        // notification expires during a pause.
        if (source.oneShot && !waits) {
            mStolenOneShots.insert(entity);
        }
    }
    if (!valid) {
        source.isPlaying = false;
    }

    // A Play on an assignment frame is still a single request. Do not poll play() or
    // carry it over to a different clip. Stop also cancels it while the game is paused.
    const auto state = source.clip.state();
    const bool loading = state == assets::asset_state::QUEUED || state == assets::asset_state::LOADING ||
      state == assets::asset_state::FINALISING ||
      (state == assets::asset_state::UNLOADED && source.clip.is_bound() && mServices->assetDatabase != nullptr &&
       mServices->assetDatabase->is_import_deferred(source.clip.id()));
    const auto pending = mWaiting.find(entity);
    if (pending != mWaiting.end()) {
        const auto command = source.playbackRequest;
        if (command == audio::audio_playback_request::PAUSE || command == audio::audio_playback_request::RESUME) {
            pending->second.paused = command == audio::audio_playback_request::PAUSE;
        }
        if (pending->second.clip != source.clip.id() || command == audio::audio_playback_request::STOP ||
            command == audio::audio_playback_request::PLAY || (!loading && source.clip.get() == nullptr)) {
            mWaiting.erase(entity);
        } else if (!held && !loading && !pending->second.paused) {
            mWaiting.erase(entity);
            start_voice(entity, source);
            valid = engine.is_valid(source.handle.voice);
        }
    }

    switch (waits ? audio::audio_playback_request::NONE : source.playbackRequest) {
        case audio::audio_playback_request::PLAY:
            // The old voice is given back, not only stopped: a retained voice that is merely
            // stopped stays in the engine's table for good, one entry per replay.
            release_voice_of(entity);
            source.handle.voice = {};
            if (loading) {
                mWaiting.insert_or_assign(entity, waiting_play{source.clip.id()});
                mStolenOneShots.erase(entity);
            } else {
                start_voice(entity, source);
            }
            valid = engine.is_valid(source.handle.voice);
            ++mStats.requestsHandled;
            break;
        case audio::audio_playback_request::STOP:
            engine.cancel_source_fade(entity.to_u64());
            if (valid) {
                engine.stop(source.handle.voice);
            }
            source.handle.flags |= audio::source_handle::FLAG_STARTED_ONCE;
            ++mStats.requestsHandled;
            break;
        case audio::audio_playback_request::PAUSE:
            if (valid) {
                engine.pause(source.handle.voice);
            } else if (loading && source.playOnStart && !source.handle.started_once()) {
                mWaiting.insert_or_assign(entity, waiting_play{source.clip.id(), true});
            }
            ++mStats.requestsHandled;
            break;
        case audio::audio_playback_request::RESUME:
            if (valid) {
                engine.resume(source.handle.voice);
            }
            ++mStats.requestsHandled;
            break;
        case audio::audio_playback_request::NONE:
            break;
    }
    if (!waits) {
        source.playbackRequest = audio::audio_playback_request::NONE;
    }

    // The request has been consumed, but its fade still belongs to the voice we are waiting for.
    // Keep checking the clip and volume while paused, even after the clip finishes loading.
    const bool pendingPlay = !valid && !mWaiting.empty() && mWaiting.contains(entity);
    if (!valid && !held && !loading && source.playOnStart && !source.handle.started_once() && !pendingPlay) {
        start_voice(entity, source);
        valid = engine.is_valid(source.handle.voice);
    }

    if (!waits) {
        engine.sync_source_fade(entity.to_u64(), source, pendingPlay);
    }
    if (valid) {
        engine.apply_source(source.handle.voice, source, group_of(source));
        motion_sample &motion = mVoices.at(entity).motion;
        if (source.spatial && transform != nullptr) {
            motion.update(position_of(transform->matrix), delta);
            mPositions.push_back({source.handle.voice, motion.position, motion.velocity});
        } else if (motion.valid) {
            // The mixer remembers the last velocity even when it no longer receives positions.
            mPositions.push_back({source.handle.voice, motion.position, math::vec3(0.0f)});
            motion = {};
        }
    }
    source.isPlaying = valid && engine.is_playing(source.handle.voice);
}

void audio_subsystem::rest_source(ecs::entity entity, audio::audio_source &source, bool entityOff) {
    mStolenOneShots.erase(entity);
    mWaiting.erase(entity);
    if (source.playbackRequest == audio::audio_playback_request::PLAY) {
        // Said once: a script may ask in every frame.
        told_off &told = mToldOff[entity];
        bool &said = entityOff ? told.entity : told.source;
        if (!said) {
            said = true;
            CONJURE_LOG_WARN(
              LOG_ENGINE,
              "audio: '{}' is asked to play, but {} is switched off. This is said once until it is on again.",
              name_of(*mServices->world, entity),
              entityOff ? "its entity or a parent of it" : "its audio_source"
            );
        }
    }
    mServices->audio->cancel_source_fade(entity.to_u64());
    release_voice_of(entity);
    source.handle = {};
    source.isPlaying = false;
    source.playbackRequest = audio::audio_playback_request::NONE;
}

void audio_subsystem::finish_one_shots(ecs::system_context &context) {
    audio::audio_engine &engine = *mServices->audio;
    const std::span<const audio::voice_id> finished = engine.finished_voices();
    mStats.oneShotsFinished = 0;
    // FRAME_END runs while paused. Wait for a frame that simulated, including a single step
    // that has already returned the application to PAUSED by the time this system runs.
    if (!mStolenOneShots.empty() && mContext != nullptr && mContext->time != nullptr
      && mContext->time->simulatedThisFrame) {
        const ecs::world &world = context.world();
        for (const ecs::entity entity : mStolenOneShots) {
            const audio::audio_source *source = world.get<audio::audio_source>(entity);
            if (source == nullptr || !source->oneShot || !source->handle.started_once()
              || source->handle.voice.is_valid() || source->playbackRequest == audio::audio_playback_request::PLAY) {
                continue;
            }
            context.commands().destroy_entity(entity);
            ++mStats.oneShotsFinished;
        }
        mStolenOneShots.clear();
    }
    if (finished.empty()) {
        return;
    }

    ecs::command_buffer &commands = context.commands();
    context.view<audio::audio_source>().for_each([&](ecs::entity entity, audio::audio_source &source) {
        if (!source.handle.voice.is_valid()) {
            return;
        }
        const bool ended = std::find(finished.begin(), finished.end(), source.handle.voice) != finished.end();
        if (!ended) {
            return;
        }
        // A copy that carries another entity's handle sees that voice end too; only the owner gives it back
        // and may destroy its entity for it (the copy is reset by the next engine.audio_sync).
        const auto owned = mVoices.find(entity);
        if (owned == mVoices.end() || owned->second.id != source.handle.voice) {
            return;
        }
        // The voice is retained, so it stays in the engine's table until it is released.
        engine.release(source.handle.voice);
        mVoices.erase(owned);
        source.isPlaying = false;
        source.handle.voice = {};
        if (source.oneShot) {
            commands.destroy_entity(entity);
            ++mStats.oneShotsFinished;
        }
    });
}

void audio_subsystem::start_voice(ecs::entity entity, audio::audio_source &source) {
    audio::audio_engine &engine = *mServices->audio;
    audio::play_params params = audio::play_params_from(source, group_of(source));
    core::result<audio::voice_id> started = engine.play(source.clip, params);
    if (!started.has_value()) {
        // A manual Play waits only while its clip is in flight. The loader reports a failed read.
        return;
    }
    source.handle.voice = started.value();
    source.handle.clipVersion = source.clip.version();
    source.handle.flags |= audio::source_handle::FLAG_STARTED_ONCE;
    mStolenOneShots.erase(entity);
    mVoices.insert_or_assign(entity, owned_voice{.id = started.value()});
    ++mStats.voicesStarted;
}

void audio_subsystem::adopt_or_reset(ecs::entity entity, audio::audio_source &source) {
    const auto owned = mVoices.find(entity);
    const audio::voice_id ownedVoice = owned != mVoices.end() ? owned->second.id : audio::voice_id{};
    if (source.handle.voice == ownedVoice) {
        return;
    }
    // The handle is plain component bytes: a duplicated entity, a prefab instance of a playing source and a
    // restored scene snapshot all carry one that names a voice this entity never started. Releasing or
    // steering through it would act on another entity's voice (or on whatever reuses its slot), so the
    // component starts over as a fresh one instead; its entity's own voice, if the component no longer names
    // it, is given back.
    if (ownedVoice.is_valid()) {
        mServices->audio->release(ownedVoice);
        mVoices.erase(owned);
    }
    source.handle = {};
    source.isPlaying = false;
    // Play may still be queued. Leave that request's fade for the new voice to pick up during sync.
    mServices->audio->reset_fade_cursor(entity.to_u64());
}

void audio_subsystem::release_voice_of(ecs::entity entity) {
    const auto owned = mVoices.find(entity);
    if (owned == mVoices.end()) {
        return;
    }
    if (mServices->audio != nullptr) {
        // Stops it with the engine's short ramp when it still plays and frees the entry once the mixer
        // acknowledged; a voice that already ended is freed at once.
        mServices->audio->release(owned->second.id);
    }
    mVoices.erase(owned);
}

audio::group_id audio_subsystem::group_of(const audio::audio_source &source) const noexcept {
    if (source.group.is_null()) {
        return audio::MASTER_GROUP;
    }
    const audio::group_id found = mServices->audio->find_group(source.group);
    return found.is_valid() ? found : audio::MASTER_GROUP;
}

#endif
