#pragma once

#if defined(CONJURE_WITH_AUDIO) && CONJURE_WITH_AUDIO

#include "conjure/audio/clip.h"
#include "conjure/audio/voice.h"
#include "conjure/core/event.h"
#include "conjure/core/types.h"

#include <array>
#include <atomic>
#include <vector>

namespace conjure::audio {
    class audio_engine;
}

namespace conjure::editor {
    class editor_context;
}

namespace conjure::editor::ui {
    struct sound_peak {
        f32 low = 0.0f;
        f32 high = 0.0f;
    };

    // The envelope always covers the full clip. A music track needs at most 128 KiB
    // of peaks, regardless of its length, and no second copy decoded to PCM.
    struct sound_waveform {
        static constexpr usize MAX_PEAKS = 8192;
        std::array<std::vector<sound_peak>, 2> channels = {};

        [[nodiscard]] bool scan(const audio::audio_clip &clip, const std::atomic<bool> &cancelled);
    };

    // A listening voice belongs to a tab, never to an entity or a game mix group.
    // Even a paused or still priming voice must stop before Play or an engine restart.
    class sound_player {
        private:
            core::event_subscription mListening = {};
            audio::audio_engine *mMixer = nullptr;
            audio::voice_id mVoice = {};
            f64 mPosition = 0.0;
            f32 mVolume = 0.65f;
            bool mLoop = false;
            bool mPlaying = false;

        public:
            sound_player() = default;
            ~sound_player();
            sound_player(const sound_player &) = delete;
            sound_player &operator=(const sound_player &) = delete;

            [[nodiscard]] bool play(editor_context &context, const audio::audio_clip &clip);
            void pause();
            void stop();
            void seek(f64 seconds, f64 length);
            void volume(f32 gain);
            void loop(bool repeat);
            void update(const audio::clip_info &clip);

            [[nodiscard]] f64 position() const noexcept {
                return mPosition;
            }

            [[nodiscard]] bool playing() const noexcept {
                return mPlaying;
            }

            [[nodiscard]] bool looping() const noexcept {
                return mLoop;
            }

            [[nodiscard]] f32 volume() const noexcept {
                return mVolume;
            }
    };
}

#endif
