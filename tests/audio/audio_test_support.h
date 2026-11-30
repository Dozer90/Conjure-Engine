#pragma once

#include "conjure/audio/audio_engine.h"
#include "conjure/audio/null_backend.h"

#include "conjure/core/types.h"

#include <chrono>
#include <thread>

// Shared helpers of the engine-level audio tests: a null-backend settings block and frame stepping.

namespace conjure::testing {

    /// <summary>
    /// 1/60 s, the frame the engine tests step by (800 frames at 48 kHz).
    /// </summary>
    inline constexpr f32 FRAME_SECONDS = 1.0f / 60.0f;
    inline constexpr u32 FRAME_FRAMES = 800;

    /// <summary>
    /// Settings for a headless engine at 48 kHz.
    /// </summary>
    [[nodiscard]] inline audio::audio_settings null_settings() {
        audio::audio_settings settings = {};
        settings.backend = audio::audio_backend_kind::NULL_BACKEND;
        settings.sampleRate = 48000;
        return settings;
    }

    /// <summary>
    /// Runs update(FRAME_SECONDS) + end_frame() 'frames' times.
    /// </summary>
    inline void step_frames(audio::audio_engine &engine, u32 frames) {
        for (u32 frame = 0; frame < frames; ++frame) {
            engine.update(FRAME_SECONDS);
            engine.end_frame();
        }
    }

    /// <summary>
    /// Runs frames until the voice is no longer playing or 'maxFrames' elapsed; returns the count.
    /// </summary>
    inline u32 step_until_ended(audio::audio_engine &engine, audio::voice_id voice, u32 maxFrames) {
        u32 frames = 0;
        while (frames < maxFrames && engine.is_playing(voice)) {
            engine.update(FRAME_SECONDS);
            engine.end_frame();
            ++frames;
        }
        return frames;
    }

    /// <summary>
    /// Runs frames until the voice is no longer playing or 'timeout' of wall time passed, calling 'onFrame' after
    /// each one; returns the count. A streamed clip decodes on job-system workers, and a loop that spins can outrun
    /// them on a loaded machine and starve the voice for any number of frames, so this loop sleeps a millisecond
    /// between frames the way a real frame loop leaves time, and is bounded by time rather than by a frame count.
    /// </summary>
    template <typename OnFrame>
    inline u32 step_until_ended_paced(
      audio::audio_engine &engine,
      audio::voice_id voice,
      std::chrono::milliseconds timeout,
      OnFrame &&onFrame
    ) {
        const std::chrono::steady_clock::time_point deadline = std::chrono::steady_clock::now() + timeout;
        u32 frames = 0;
        while (engine.is_playing(voice) && std::chrono::steady_clock::now() < deadline) {
            engine.update(FRAME_SECONDS);
            engine.end_frame();
            ++frames;
            onFrame();
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return frames;
    }

    /// <summary>
    /// The null backend's snapshot of a mixer slot.
    /// </summary>
    [[nodiscard]] inline const audio::null_voice_stats &slot_stats(audio::audio_engine &engine, u32 slot) {
        return engine.null_backend_instance()->stats().voices[slot];
    }
}
