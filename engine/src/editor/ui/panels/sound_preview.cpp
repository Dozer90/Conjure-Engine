#include "editor/ui/panels/sound_preview.h"

#if defined(CONJURE_WITH_AUDIO) && CONJURE_WITH_AUDIO

#include "conjure/editor/editor_context.h"
#include "conjure/editor/play_controller.h"

#include "conjure/audio/audio_engine.h"
#include "conjure/audio/decoder.h"
#include "conjure/engine/engine_context.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <span>

namespace conjure::editor::ui {

    bool sound_waveform::scan(const audio::audio_clip &clip, const std::atomic<bool> &cancelled) {
        const usize count = clip.info.format.channels;
        if (!clip.is_valid() || count == 0 || count > channels.size() || cancelled.load()) {
            return false;
        }
        audio::streaming_decoder decoder = {};
        if (clip.is_streamed()) {
            const auto opened = decoder.open(*clip.encoded, clip.info.frameCount);
            if (!opened || decoder.info().format.channels != count) {
                return false;
            }
        }
        const u64 frames = clip.info.frameCount;
        const u64 stride = 1 + (frames - 1) / MAX_PEAKS;
        const auto width = static_cast<usize>(1 + (frames - 1) / stride);
        for (usize channel = 0; channel < channels.size(); ++channel) {
            channels[channel].assign(channel < count ? width : 0, sound_peak{});
        }
        std::array<f32, 8192> scratch = {};
        u64 first = 0;
        while (first < frames) {
            if (cancelled.load(std::memory_order_relaxed)) {
                return false;
            }
            const usize block = static_cast<usize>(std::min<u64>(scratch.size() / count, frames - first));
            std::span<const f32> samples = {};
            if (clip.is_streamed()) {
                const usize read = decoder.read(std::span(scratch).first(block * count));
                if (read == 0) {
                    return false;
                }
                samples = std::span(scratch).first(read * count);
            } else {
                samples = clip.pcm->samples().subspan(static_cast<usize>(first) * count, block * count);
            }
            for (usize i = 0; i < samples.size(); i += count, ++first) {
                const usize bucket = static_cast<usize>(first / stride);
                for (usize channel = 0; channel < count; ++channel) {
                    auto &peak = channels[channel][bucket];
                    const f32 sample = samples[i + channel];
                    if (std::isfinite(sample)) {
                        peak.low = std::min(peak.low, sample);
                        peak.high = std::max(peak.high, sample);
                    }
                }
            }
        }
        return true;
    }

    sound_player::~sound_player() {
        stop();
    }

    bool sound_player::play(editor_context &context, const audio::audio_clip &clip) {
        auto *mixer = context.engine_context().audio;
        if (!context.play().can_listen() || !mixer) {
            return false;
        }
        update(clip.info);
        if (mMixer) {
            mMixer->resume(mVoice);
        } else {
            if (mPosition >= clip.duration_seconds()) {
                mPosition = 0.0;
            }
            const auto started = mixer->play(clip, {.volume = mVolume, .loop = mLoop, .startSeconds = mPosition});
            if (!started) {
                return false;
            }
            mVoice = *started;
            mMixer = mixer;
            mListening = context.on_end_listening().subscribe([this] { stop(); });
        }
        mPlaying = true;
        return true;
    }

    void sound_player::pause() {
        if (mMixer && mPlaying) {
            mMixer->pause(mVoice);
            mPlaying = false;
        }
    }

    void sound_player::stop() {
        if (mListening.is_active()) {
            mMixer->stop(mVoice, 0.0f);
            mListening.release();
        }
        mMixer = nullptr;
        mVoice = {};
        mPosition = 0.0;
        mPlaying = false;
    }

    void sound_player::seek(f64 seconds, f64 length) {
        mPosition = std::clamp(seconds, 0.0, length);
        if (mMixer) {
            mMixer->seek(mVoice, mPosition);
        }
    }

    void sound_player::volume(f32 gain) {
        mVolume = std::clamp(gain, 0.0f, 1.0f);
        if (mMixer) {
            mMixer->set_volume(mVoice, mVolume);
        }
    }

    void sound_player::loop(bool repeat) {
        mLoop = repeat;
        if (mMixer) {
            mMixer->set_loop(mVoice, mLoop);
        }
    }

    void sound_player::update(const audio::clip_info &clip) {
        if (!mMixer) {
            return;
        }
        const auto voice = mMixer->voice(mVoice);
        if (!voice || !mMixer->is_playing(mVoice)) {
            stop();
            return;
        }
        mPosition = static_cast<f64>(voice->cursorFrames) / static_cast<f64>(clip.format.sampleRate);
    }
}

#endif
