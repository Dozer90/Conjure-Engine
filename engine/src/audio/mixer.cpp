#include "audio/mixer.h"
#include "conjure/audio/clip.h"

#include "conjure/core/math.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>

using namespace conjure;
using namespace conjure::audio;

namespace {
    constexpr f32 STOP_SILENCE_THRESHOLD = 1.0e-4f;

    [[nodiscard]] inline u8 raw(voice_state state) noexcept {
        return static_cast<u8>(state);
    }

    [[nodiscard]] inline voice_state state_of(const mixer_voice &voice) noexcept {
        return static_cast<voice_state>(voice.state.load(std::memory_order_relaxed));
    }

    inline void set_state(mixer_voice &voice, voice_state state) noexcept {
        voice.state.store(raw(state), std::memory_order_release);
    }

    /// <summary>
    /// Constant-power pan gains for a mono signal.
    /// </summary>
    inline void constant_power_pan(f32 pan, f32 &left, f32 &right) noexcept {
        const f32 angle = (pan + 1.0f) * math::QUARTER_PI;
        left = std::cos(angle);
        right = std::sin(angle);
    }

    /// <summary>
    /// Balance gains for a stereo signal: unity at centre, the far channel fades linearly.
    /// </summary>
    inline void balance_pan(f32 pan, f32 &left, f32 &right) noexcept {
        left = pan <= 0.0f ? 1.0f : 1.0f - pan;
        right = pan >= 0.0f ? 1.0f : 1.0f + pan;
    }

    inline void start_ramp(f32 current, f32 target, u32 frames, f32 &step, u32 &remaining) noexcept {
        remaining = frames == 0 ? 1 : frames;
        step = (target - current) / static_cast<f32>(remaining);
    }
}

/*===========================================================================*/
/*===========================================================================*/
// Constructors and destructors

mixer::mixer(u32 sampleRate) :
    mSampleRate(sampleRate) {}

mixer::~mixer() {}


/*===========================================================================*/
/*===========================================================================*/
// Public methods

void mixer::render(f32 *out, u32 frameCount) noexcept {
    mRenderCalls.fetch_add(1, std::memory_order_relaxed);

    u32 rendered = 0;
    while (rendered < frameCount) {
        const u32 blockFrames = std::min(frameCount - rendered, MIX_BLOCK_FRAMES);
        render_block(blockFrames);
        std::memcpy(
          out + static_cast<usize>(rendered) * MIX_CHANNELS,
          mMixBlock.data(),
          static_cast<usize>(blockFrames) * MIX_CHANNELS * sizeof(f32)
        );
        rendered += blockFrames;
    }

    mFramesRendered.fetch_add(frameCount, std::memory_order_relaxed);
}

void mixer::render_callback(void *user, f32 *output, u32 frameCount) noexcept {
    static_cast<mixer *>(user)->render(output, frameCount);
}


/*===========================================================================*/
/*===========================================================================*/
// Private methods: commands

void mixer::apply_commands() noexcept {
    voice_command command = {};
    u32 budget = command_ring::capacity();
    while (budget > 0 && mCommands.try_pop(command)) {
        apply_command(command);
        --budget;
    }
}

void mixer::apply_command(const voice_command &command) noexcept {
    mCommandsApplied.fetch_add(1, std::memory_order_relaxed);

    switch (command.kind) {
        case command_kind::SET_GROUP_GAIN:
            if (command.groupIndex < MAX_GROUPS) {
                // The ramp keeps sound that is playing free of a click (code sweep F320);
                // settle_silent_groups() ends it at once where there is none. Without a fade (a new group) the
                // gain is there now, so a second change behind this one starts from it and not from the gain of
                // the slot's last occupant.
                mGroupGain[command.groupIndex].set(command.payload.scalar, command.fadeFrames);
            }
            return;
        case command_kind::SET_GROUP_PAUSED:
            if (command.groupIndex < MAX_GROUPS) {
                // The producer can be interrupted, the ring can spill or this block can run out
                // of command budget. Keep the indices across blocks until the last one arrives.
                static_assert(MAX_GROUPS <= 32);
                mPendingGroupPauses |= u32{1} << command.groupIndex;
                if (command.moreGroupPauses) {
                    return;
                }
                while (mPendingGroupPauses != 0) {
                    const usize index = static_cast<usize>(std::countr_zero(mPendingGroupPauses));
                    mPendingGroupPauses &= mPendingGroupPauses - 1;
                    mGroupPaused[index] = command.payload.flag;
                    mGroupPauseFrames[index] = command.fadeFrames;
                }
            }
            return;
        case command_kind::SET_MASTER_PAUSED:
            mMasterPaused = command.payload.flag;
            mMasterPauseFrames = command.fadeFrames;
            return;
        default:
            break;
    }

    if (command.voiceIndex >= MAX_VOICES) {
        mCommandsDropped.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    mixer_voice &voice = mVoices[command.voiceIndex];

    if (command.kind == command_kind::PLAY) {
        apply_play(voice, command);
        return;
    }

    // Everything below addresses a live occupant: a mismatching generation is stale traffic.
    if (voice.generation.load(std::memory_order_relaxed) != command.generation) {
        mCommandsDropped.fetch_add(1, std::memory_order_relaxed);
        return;
    }

    const voice_state current = state_of(voice);
    switch (command.kind) {
        case command_kind::STOP:
            if (current == voice_state::PAUSED
              || (current == voice_state::PLAYING && voice.pauseGain.current == 0.0f
                && (voice.userPaused || mMasterPaused || mGroupPaused[voice.groupIndex]))) {
                // A group or master pause leaves the slot PLAYING. End a silent voice here, before
                // a later unpause or group removal in this block can make the stop fade audible.
                finish_voice(voice, command.voiceIndex, event_kind::STOPPED);
                return;
            }
            if (current == voice_state::PLAYING || current == voice_state::STOPPING) {
                voice.gainTarget = 0.0f;
                start_ramp(voice.gainCurrent, 0.0f, command.fadeFrames, voice.gainStep, voice.gainRampFrames);
                set_state(voice, voice_state::STOPPING);
            }
            return;
        case command_kind::PAUSE:
            if (current == voice_state::PLAYING) {
                voice.userPaused = true;
                voice.pauseFrames = command.fadeFrames;
                if (command.fadeFrames == 0) {
                    // The streamed seek parks the reader at once. Only the mixer knows whether the
                    // previous samples had already faded, including under group and master pauses.
                    voice.seekFromFull = voice.pauseGain.current == 1.0f;
                    voice.pauseGain.set(0.0f, 0);
                    set_state(voice, voice_state::PAUSED);
                    emit(event_kind::PAUSED, command.voiceIndex, voice, static_cast<u64>(voice.cursor));
                }
            }
            return;
        case command_kind::RESUME:
            voice.userPaused = false;
            voice.pauseFrames = command.afterSeek && voice.seekFromFull ? 0 : command.fadeFrames;
            voice.seekFromFull = false;
            if (current == voice_state::PAUSED) {
                set_state(voice, voice_state::PLAYING);
                emit(event_kind::RESUMED, command.voiceIndex, voice, static_cast<u64>(voice.cursor));
            }
            voice.resumesApplied.fetch_add(1, std::memory_order_release);
            return;
        case command_kind::SET_GAIN:
            if (current != voice_state::STOPPING) {
                voice.gainTarget = command.payload.scalar;
                start_ramp(
                  voice.gainCurrent,
                  voice.gainTarget,
                  command.fadeFrames,
                  voice.gainStep,
                  voice.gainRampFrames
                );
            }
            return;
        case command_kind::SET_PAN:
            voice.panTarget = command.payload.scalar;
            start_ramp(voice.panCurrent, voice.panTarget, command.fadeFrames, voice.panStep, voice.panRampFrames);
            return;
        case command_kind::SET_STEP:
            voice.step = command.payload.step;
            return;
        case command_kind::SET_LOOP:
            voice.loop = command.payload.flag;
            return;
        case command_kind::SEEK:
            if (voice.userPaused || mMasterPaused || mGroupPaused[voice.groupIndex]) {
                // Seeking a paused voice must hold the new frame even if its fade was still running.
                voice.pauseGain.set(0.0f, 0);
            }
            if (voice.clipFrames > 0) {
                const u64 frame = std::min(command.payload.frame, voice.clipFrames - 1);
                voice.cursor = static_cast<f64>(frame);
                voice.publishedCursor.store(frame, std::memory_order_relaxed);
                voice.heldCount = 0;
                voice.heldLast = false;
                voice.streamFrac = 0.0;
            }
            // Counted even when there is nothing to move, after the cursor (see mixer_voice): the main
            // thread counts every SEEK it sends to this occupant.
            voice.seeksApplied.fetch_add(1, std::memory_order_release);
            return;
        case command_kind::SET_GROUP: {
            const u8 group = static_cast<u8>(command.groupIndex < MAX_GROUPS ? command.groupIndex : 0);
            if (voice.groupIndex != group) {
                voice.groupIndex = group;
                voice.moveFrames = command.fadeFrames;
                voice.pauseFrames = command.fadeFrames;
            }
            return;
        }
        case command_kind::SET_DOWNMIX:
            voice.downmix = command.payload.flag && voice.channels == 2;
            return;
        case command_kind::PLAY:
        case command_kind::SET_GROUP_GAIN:
        case command_kind::SET_GROUP_PAUSED:
        case command_kind::SET_MASTER_PAUSED:
            return;
    }
}

void mixer::apply_play(mixer_voice &voice, const voice_command &command) noexcept {
    const play_payload &play = command.payload.play;

    // Every plain field and the state are written first; the generation is published last with
    // release semantics (see the ordering contract on mixer_voice), so a main-thread reader that
    // sees the new occupant's generation never pairs it with the previous occupant's terminal state.
    voice.samples = play.pcm != nullptr ? play.pcm->samples().data() : nullptr;
    voice.clipFrames = play.pcm != nullptr ? play.pcm->frame_count() : play.clipFrames;
    voice.stream = play.stream;
    voice.channels = static_cast<u16>(play.channels == 2 ? 2 : 1);
    voice.loop = play.loop;
    voice.downmix = play.downmix && voice.channels == 2;
    voice.groupIndex = static_cast<u8>(command.groupIndex < MAX_GROUPS ? command.groupIndex : 0);
    voice.step = play.step;
    voice.gainCurrent = play.gain;
    voice.gainTarget = play.gain;
    voice.gainStep = 0.0f;
    voice.gainRampFrames = 0;
    voice.panCurrent = play.pan;
    voice.panTarget = play.pan;
    voice.panStep = 0.0f;
    voice.panRampFrames = 0;
    voice.heldCount = 0;
    voice.heldLast = false;
    voice.streamFrac = 0.0;
    voice.underrunReported = false;
    voice.playbackFrames.store(0, std::memory_order_relaxed);
    voice.everMixed = false;
    voice.seekFromFull = false;
    voice.mixedLastBlock = false;
    voice.userPaused = play.startPaused;
    voice.pauseGain.set(play.startPaused ? 0.0f : 1.0f, 0);
    voice.groupGain = {};
    voice.pauseFrames = 0;
    voice.moveFrames = 0;

    const u64 startFrame = voice.clipFrames > 0 ? std::min(play.startFrame, voice.clipFrames - 1) : 0;
    voice.cursor = static_cast<f64>(startFrame);
    voice.publishedCursor.store(startFrame, std::memory_order_relaxed);
    voice.seeksApplied.store(0, std::memory_order_relaxed);
    voice.resumesApplied.store(0, std::memory_order_relaxed);

    set_state(voice, play.startPaused ? voice_state::PAUSED : voice_state::PLAYING);
    voice.generation.store(command.generation, std::memory_order_release);
    emit(event_kind::STARTED, command.voiceIndex, voice, startFrame);
}


/*===========================================================================*/
/*===========================================================================*/
// Private methods: rendering

/// <summary>
/// Ends the gain ramp of every group in which nothing sounds: no voice of it was heard in the last block and still
/// plays. There is no click to avoid, and a voice that starts now must start at the new gain. It runs after all
/// commands of the block, because the voices can be paused, moved or stopped behind the gain change.
/// </summary>
void mixer::settle_silent_groups() noexcept {
    if (std::none_of(mGroupGain.begin(), mGroupGain.end(), [](const gain_ramp &group) {
            return group.framesLeft > 0;
        })) {
        return;
    }
    std::array<bool, MAX_GROUPS> sounding = {};
    for (const mixer_voice &voice : mVoices) {
        const voice_state state = state_of(voice);
        if (voice.mixedLastBlock && (state == voice_state::PLAYING || state == voice_state::STOPPING)) {
            sounding[voice.groupIndex] = true;
        }
    }
    for (u32 index = 0; index < MAX_GROUPS; ++index) {
        gain_ramp &group = mGroupGain[index];
        if (group.framesLeft > 0 && !sounding[index]) {
            group.current = group.target;
            group.framesLeft = 0;
        }
    }
}

void mixer::render_block(u32 frameCount) noexcept {
    if (mOutputInterrupted.exchange(false, std::memory_order_relaxed)) {
        for (mixer_voice &voice : mVoices) {
            voice.mixedLastBlock = false;
        }
    }
    mGroupPauseFrames.fill(0);
    mMasterPauseFrames = 0;
    apply_commands();
    settle_silent_groups();   // reads mixedLastBlock of the last block
    std::fill_n(mMixBlock.data(), static_cast<usize>(frameCount) * MIX_CHANNELS, 0.0f);

    u32 active = 0;
    for (u32 index = 0; index < MAX_VOICES; ++index) {
        mixer_voice &voice = mVoices[index];
        const voice_state state = state_of(voice);
        if (state != voice_state::PLAYING && state != voice_state::PAUSED && state != voice_state::STOPPING) {
            continue;
        }
        // One envelope for the combined pause decision. Reversing direction retraces only the part heard.
        const bool paused = voice.userPaused || mMasterPaused || mGroupPaused[voice.groupIndex];
        const f32 target = paused ? 0.0f : 1.0f;
        gain_ramp &fade = voice.pauseGain;
        if (!voice.everMixed || (paused && !voice.mixedLastBlock)) {
            // No previous sample to smooth. After an interruption even an unfinished pause parks now.
            fade.set(target, 0);
        } else if (target != fade.target) {
            const u32 duration = std::max({voice.pauseFrames, mMasterPauseFrames, mGroupPauseFrames[voice.groupIndex]});
            const f64 distance = std::abs(static_cast<f64>(target - fade.current));
            const u32 remaining = static_cast<u32>(std::round(distance * static_cast<f64>(duration)));
            fade.set(target, remaining);
        }
        voice.pauseFrames = 0;

        // A move starts at the actual last gain, even when a previous move or a group ramp is unfinished.
        // A move into a paused group fades the old level to silence before adopting the new group's level.
        const gain_ramp &group = mGroupGain[voice.groupIndex];
        const u32 frames = paused ? std::min(frameCount, fade.framesLeft) : frameCount;
        if (!voice.mixedLastBlock || voice.moveFrames == 0) {
            voice.groupGain = group;
            voice.moveFrames = 0;
        } else if (paused) {
            voice.groupGain.set(voice.groupGain.current, 0);
        } else {
            voice.moveFrames = std::max(voice.moveFrames, group.framesLeft);
            voice.groupGain.set(group.target, voice.moveFrames);
            voice.moveFrames -= std::min(frames, voice.moveFrames);
        }

        if (frames > 0) {
            // A shorter stop must not read on into the end of the clip after reaching silence.
            const bool stopping = paused && state == voice_state::STOPPING;
            const u32 requested = stopping ? std::min(frames, voice.gainRampFrames) : frames;
            const u32 mixed = render_voice(voice, index, requested);
            // A pause still reaches silence on time if the ring runs dry. On resume, save the rest
            // of the fade for the next samples, even across a partial refill.
            if (!paused && mixed > 0) {
                // Single writer. Publish once per block, including silent playback.
                const u64 previous = voice.playbackFrames.load(std::memory_order_relaxed);
                voice.playbackFrames.store(previous + mixed, std::memory_order_relaxed);
            }
            voice.everMixed = voice.everMixed || mixed > 0;
            fade.advance(paused ? frames : mixed);
            voice.groupGain.advance(frames);
        }
        voice.mixedLastBlock = !paused || fade.framesLeft > 0;
        if (!voice.mixedLastBlock) {
            // Only now may a streamed seek reset the ring. A natural end during the fade wins over PAUSED.
            if (state_of(voice) == voice_state::STOPPING) {
                finish_voice(voice, index, event_kind::STOPPED);
                continue;
            }
            if (voice.userPaused && state_of(voice) == voice_state::PLAYING) {
                set_state(voice, voice_state::PAUSED);
                emit(event_kind::PAUSED, index, voice, static_cast<u64>(voice.cursor));
            }
        }
        ++active;
    }
    mActiveVoices.store(active, std::memory_order_relaxed);
    advance_group_gains(frameCount);

    for (usize sample = 0; sample < static_cast<usize>(frameCount) * MIX_CHANNELS; ++sample) {
        mMixBlock[sample] = std::clamp(mMixBlock[sample], -1.0f, 1.0f);
    }
}

u32 mixer::render_voice(mixer_voice &voice, u32 index, u32 frameCount) noexcept {
    advance_pan(voice, frameCount);
    voice.underrunReported = false;

    f32 leftPan = 1.0f;
    f32 rightPan = 1.0f;
    if (voice.channels == 2 && !voice.downmix) {
        balance_pan(voice.panCurrent, leftPan, rightPan);
    } else {
        constant_power_pan(voice.panCurrent, leftPan, rightPan);
    }

    const u32 mixed = voice.stream != nullptr
      ? render_stream_voice(voice, index, frameCount, leftPan, rightPan)
      : render_pcm_voice(voice, index, frameCount, leftPan, rightPan);

    if (state_of(voice) == voice_state::STOPPING && voice.gainRampFrames == 0
      && voice.gainCurrent <= STOP_SILENCE_THRESHOLD) {
        finish_voice(voice, index, event_kind::STOPPED);
    }
    voice.publishedCursor.store(static_cast<u64>(voice.cursor), std::memory_order_relaxed);
    return mixed;
}

u32 mixer::render_pcm_voice(mixer_voice &voice, u32 index, u32 frameCount, f32 leftPan, f32 rightPan) noexcept {
    if (voice.samples == nullptr || voice.clipFrames == 0) {
        finish_voice(voice, index, event_kind::FINISHED);
        return 0;
    }

    const f64 clipFrames = static_cast<f64>(voice.clipFrames);
    const u16 channels = voice.channels;

    for (u32 frame = 0; frame < frameCount; ++frame) {
        advance_gain(voice);

        const u64 position = static_cast<u64>(voice.cursor);
        const f32 fraction = static_cast<f32>(voice.cursor - static_cast<f64>(position));
        u64 next = position + 1;
        if (next >= voice.clipFrames) {
            next = voice.loop ? 0 : position;
        }
        const f32 *current = voice.samples + position * channels;
        const f32 *following = voice.samples + next * channels;

        const f32 gain = voice.gainCurrent * voice.groupGain.at(frame) * voice.pauseGain.at(frame);
        f32 left = 0.0f;
        f32 right = 0.0f;
        if (channels == 2) {
            const f32 sampleLeft = current[0] + (following[0] - current[0]) * fraction;
            const f32 sampleRight = current[1] + (following[1] - current[1]) * fraction;
            if (voice.downmix) {
                const f32 mono = 0.5f * (sampleLeft + sampleRight);
                left = mono;
                right = mono;
            } else {
                left = sampleLeft;
                right = sampleRight;
            }
        } else {
            const f32 mono = current[0] + (following[0] - current[0]) * fraction;
            left = mono;
            right = mono;
        }
        mMixBlock[static_cast<usize>(frame) * 2] += gain * leftPan * left;
        mMixBlock[static_cast<usize>(frame) * 2 + 1] += gain * rightPan * right;

        voice.cursor += voice.step;
        if (voice.cursor >= clipFrames) {
            if (!voice.loop) {
                voice.cursor = clipFrames;
                finish_voice(voice, index, event_kind::FINISHED);
                return frame + 1;
            }
            while (voice.cursor >= clipFrames) {
                voice.cursor -= clipFrames;
            }
            mLoops.fetch_add(1, std::memory_order_relaxed);
            emit(event_kind::LOOPED, index, voice, static_cast<u64>(voice.cursor));
        }
    }
    return frameCount;
}

bool mixer::ensure_stream_frames(mixer_voice &voice) noexcept {
    stream_ring &ring = *voice.stream;
    while (voice.heldCount < 2) {
        if (!ring.pop_frame(voice.held[voice.heldCount].data())) {
            break;
        }
        ++voice.heldCount;
    }
    if (voice.heldCount == 2) {
        return true;
    }
    if (!ring.end_of_stream()) {
        return false;
    }
    if (voice.heldCount == 1) {
        voice.held[1] = voice.held[0];
        voice.heldCount = 2;
        voice.heldLast = true;
        return true;
    }
    return false;
}

u32 mixer::render_stream_voice(mixer_voice &voice, u32 index, u32 frameCount, f32 leftPan, f32 rightPan) noexcept {
    const u16 channels = voice.channels;
    const f64 clipFrames = static_cast<f64>(voice.clipFrames);

    for (u32 frame = 0; frame < frameCount; ++frame) {
        if (!ensure_stream_frames(voice)) {
            if (voice.stream->end_of_stream() && voice.heldCount == 0) {
                finish_voice(voice, index, event_kind::FINISHED);
                return frame;
            }
            if (!voice.underrunReported) {
                voice.underrunReported = true;
                mUnderruns.fetch_add(1, std::memory_order_relaxed);
                emit(event_kind::UNDERRUN, index, voice, static_cast<u64>(voice.cursor));
            }
            return frame;   // Silence for the rest of the block; the cursor holds.
        }

        advance_gain(voice);
        const f32 fraction = static_cast<f32>(voice.streamFrac);
        const f32 gain = voice.gainCurrent * voice.groupGain.at(frame) * voice.pauseGain.at(frame);
        f32 left = 0.0f;
        f32 right = 0.0f;
        if (channels == 2) {
            const f32 sampleLeft = voice.held[0][0] + (voice.held[1][0] - voice.held[0][0]) * fraction;
            const f32 sampleRight = voice.held[0][1] + (voice.held[1][1] - voice.held[0][1]) * fraction;
            if (voice.downmix) {
                const f32 mono = 0.5f * (sampleLeft + sampleRight);
                left = mono;
                right = mono;
            } else {
                left = sampleLeft;
                right = sampleRight;
            }
        } else {
            const f32 mono = voice.held[0][0] + (voice.held[1][0] - voice.held[0][0]) * fraction;
            left = mono;
            right = mono;
        }
        mMixBlock[static_cast<usize>(frame) * 2] += gain * leftPan * left;
        mMixBlock[static_cast<usize>(frame) * 2 + 1] += gain * rightPan * right;

        voice.streamFrac += voice.step;
        while (voice.streamFrac >= 1.0) {
            voice.streamFrac -= 1.0;
            voice.cursor += 1.0;
            if (voice.heldLast) {
                // The frame just consumed was the last one of the stream.
                voice.heldCount = 0;
                voice.heldLast = false;
                finish_voice(voice, index, event_kind::FINISHED);
                return frame + 1;
            }
            voice.held[0] = voice.held[1];
            voice.heldCount = 1;
            if (!ensure_stream_frames(voice)) {
                break;   // Checked again at the top of the next frame.
            }
            if (voice.loop && clipFrames > 0.0 && voice.cursor >= clipFrames) {
                voice.cursor -= clipFrames;
                mLoops.fetch_add(1, std::memory_order_relaxed);
                emit(event_kind::LOOPED, index, voice, static_cast<u64>(voice.cursor));
            }
        }
    }
    return frameCount;
}

void mixer::advance_gain(mixer_voice &voice) noexcept {
    if (voice.gainRampFrames == 0) {
        return;
    }
    voice.gainCurrent += voice.gainStep;
    --voice.gainRampFrames;
    if (voice.gainRampFrames == 0) {
        voice.gainCurrent = voice.gainTarget;
    }
}

void mixer::advance_group_gains(u32 frameCount) noexcept {
    for (gain_ramp &group : mGroupGain) {
        group.advance(frameCount);
    }
}

void mixer::advance_pan(mixer_voice &voice, u32 frameCount) noexcept {
    if (voice.panRampFrames == 0) {
        return;
    }
    const u32 advance = std::min(frameCount, voice.panRampFrames);
    voice.panCurrent += voice.panStep * static_cast<f32>(advance);
    voice.panRampFrames -= advance;
    if (voice.panRampFrames == 0) {
        voice.panCurrent = voice.panTarget;
    }
}

void mixer::finish_voice(mixer_voice &voice, u32 index, event_kind kind) noexcept {
    const voice_state state = kind == event_kind::STOPPED ? voice_state::STOPPED : voice_state::FINISHED;
    voice.publishedCursor.store(static_cast<u64>(voice.cursor), std::memory_order_relaxed);
    set_state(voice, state);
    emit(kind, index, voice, static_cast<u64>(voice.cursor));
}

void mixer::emit(event_kind kind, u32 index, const mixer_voice &voice, u64 frame) noexcept {
    voice_event event = {};
    event.kind = kind;
    event.voiceIndex = index;
    event.generation = voice.generation.load(std::memory_order_relaxed);
    event.frame = frame;
    if (!mEvents.try_push(event)) {
        mEventsDropped.fetch_add(1, std::memory_order_relaxed);
    }
}
