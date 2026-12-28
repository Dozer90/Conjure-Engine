#include "conjure/testing/doctest.h"

#include "conjure/testing/assert_capture.h"
#include "conjure/testing/log_capture.h"
#include "conjure/testing/memory_guard.h"
#include "conjure/testing/spin.h"
#include "conjure/testing/test_assets.h"

#include "audio_test_support.h"
#include "wav_builder.h"

#include "audio/audio_engine_factory.h"
#include "conjure/audio/audio_backend.h"
#include "conjure/audio/audio_engine.h"
#include "conjure/audio/audio_error.h"
#include "conjure/audio/clip_asset.h"
#include "conjure/audio/decoder.h"

#include "conjure/core/jobs/dedicated_thread.h"
#include "conjure/core/jobs/job_system.h"
#include "conjure/core/jobs/main_thread.h"
#include "conjure/core/math.h"
#include "conjure/core/vfs/native_file_system.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <format>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <stop_token>
#include <string>
#include <thread>
#include <utility>
#include <vector>

using namespace conjure;
using namespace conjure::audio;

namespace {
    // The wall time a streamed clip of half a second may take to finish beside job-system decoding: generous,
    // because the bound only stops a broken stream from hanging the run.
    constexpr std::chrono::milliseconds STREAMING_TIMEOUT = std::chrono::seconds(10);

    play_params retained(bool loop = false) {
        play_params params = {};
        params.retain = true;
        params.loop = loop;
        return params;
    }

    audio_clip streamed_clip(f64 seconds, u16 channels = 1) {
        testing::wav_spec spec = {};
        spec.channels = channels;
        spec.frameCount = static_cast<u64>(seconds * 48000.0);
        spec.amplitude = 0.5f;
        clip_import_settings settings = {};
        settings.storage = clip_storage_setting::STREAMED;
        const core::result<std::vector<byte>> blob = cook_clip(testing::build_wav(spec), settings);
        REQUIRE(blob.has_value());
        const core::result<audio_clip> clip = load_clip_blob(blob.value());
        REQUIRE(clip.has_value());
        return clip.value();
    }

    // Each poll runs a whole callback or game frame. Bound each wait for progress in a direct
    // run as well as the CTest timeout on the whole case. A busy device may pull empty blocks.
    constexpr u32 LIVE_PROGRESS_POLLS = 2'000'000;

    // A device that only pulls on request. The engine uses its normal live mixer gate and refill
    // thread. There is no hardware access, including when it retries after a refused start.
    class silent_live_output final : public audio_backend {
        private:
            backend_desc mDesc = {};
            std::atomic<device_state> mState = device_state::STOPPED;
            bool mRefuseFirst = false;

        public:
            explicit silent_live_output(bool refuseFirst) :
                mRefuseFirst(refuseFirst) {}

        public:
            [[nodiscard]] audio_backend_kind kind() const noexcept override {
                return audio_backend_kind::MINIAUDIO;
            }

            [[nodiscard]] core::result<void> start(const backend_desc &desc) override {
                stop();
                if (std::exchange(mRefuseFirst, false)) {
                    return core::make_error(audio_error::DEVICE_START_FAILED, "the output is unavailable");
                }
                if (desc.callback == nullptr) {
                    return core::make_error(audio_error::INVALID_SETTINGS, "missing callback");
                }
                mDesc = desc;
                mState.store(device_state::RUNNING);
                return {};
            }

            void stop() noexcept override {
                mState.store(device_state::STOPPED);
            }

            [[nodiscard]] device_state state() const noexcept override {
                return mState.load();
            }

            [[nodiscard]] audio_format output_format() const noexcept override {
                return mDesc.format;
            }

            [[nodiscard]] core::result<std::vector<audio_device_info>> enumerate_devices() const override {
                return std::vector<audio_device_info>{};
            }

            void update(f32) override {}

            void pull() {
                std::array<f32, MIX_BLOCK_FRAMES * MIX_CHANNELS> samples = {};
                mDesc.callback(mDesc.user, samples.data(), MIX_BLOCK_FRAMES);
            }
    };

    class live_stream_player {
        private:
            silent_live_output *mDevice = nullptr;

        public:
            audio_engine engine;

        public:
            explicit live_stream_player(bool refuseFirst = false) :
                engine(open(mDevice, refuseFirst)) {}

        private:
            static audio_engine open(silent_live_output *&selected, bool refuseFirst) {
                audio_settings settings = {};
                settings.backend = audio_backend_kind::MINIAUDIO;
                settings.periodFrames = MIX_BLOCK_FRAMES;
                const auto create = [&selected, refuseFirst](audio_backend_kind kind) {
                    REQUIRE(kind == audio_backend_kind::MINIAUDIO);
                    auto chosen = std::make_unique<silent_live_output>(refuseFirst);
                    selected = chosen.get();
                    return core::result<std::unique_ptr<audio_backend>>(std::move(chosen));
                };
                return audio::detail::audio_engine_factory::make(std::move(settings), create);
            }

        public:
            [[nodiscard]] silent_live_output &output() {
                silent_live_output &device = CONJURE_REQUIRE_NOT_NULL(mDevice);
                REQUIRE(device.state() == device_state::RUNNING);
                return device;
            }

            [[nodiscard]] voice_info info(voice_id id) const {
                const auto current = engine.voice(id);
                REQUIRE(current.has_value());
                return *current;
            }

            [[nodiscard]] voice_id start(const audio_clip &clip) {
                const auto played = engine.play(clip);
                CONJURE_REQUIRE_OK(played);
                // With inline priming one update suffices even for a pending start.
                testing::step_frames(engine, 1);
                const voice_info current = info(played.value());
                REQUIRE(current.streamed);
                REQUIRE(current.state == voice_state::PLAYING);
                return played.value();
            }

            void advance_without_updates(voice_id id) {
                REQUIRE(engine.backend_kind() == audio_backend_kind::MINIAUDIO);
                silent_live_output &device = output();
                const u64 initial = info(id).cursorFrames;
                const u64 target = initial + 3 * STREAM_RING_FRAMES;
                REQUIRE(target < info(id).clipFrames);
                // No update or end_frame. Empty pulls hold the cursor. Yield until the producer
                // supplies samples again. Each successful pull must advance the same voice.
                u64 cursor = initial;
                while (cursor <= target) {
                    const auto advanced = [&]() {
                        device.pull();
                        const auto current = engine.voice(id);
                        return !current || current->cursorFrames != cursor;
                    };
                    const bool moved = testing::spin_until_polls(advanced, LIVE_PROGRESS_POLLS);
                    CAPTURE(initial);
                    CAPTURE(target);
                    CAPTURE(cursor);
                    REQUIRE(moved);
                    const u64 next = info(id).cursorFrames;
                    REQUIRE(next > cursor);
                    cursor = next;
                }
                CHECK(info(id).state == voice_state::PLAYING);
                CHECK(cursor > target);
            }
    };

    audio_clip pcm_clip_of(const audio_clip &streamed) {
        const core::result<pcm_buffer> decoded = decode_to_pcm(*streamed.encoded, decode_options{});
        REQUIRE(decoded.has_value());
        return make_pcm_clip(std::make_shared<const pcm_buffer>(std::move(decoded).value()));
    }

    std::vector<f32> render_whole(audio_engine &engine, voice_id voice, u32 maxFrames) {
        null_backend &backend = *engine.null_backend_instance();
        backend.set_capture_frames(maxFrames * testing::FRAME_FRAMES);
        testing::step_until_ended(engine, voice, maxFrames);
        return std::vector<f32>(backend.captured().begin(), backend.captured().end());
    }

    struct stereo_peaks {
        f32 left = 0.0f;
        f32 right = 0.0f;
    };

    stereo_peaks peaks_of(std::span<const f32> interleaved) {
        stereo_peaks peaks = {};
        for (usize frame = 0; frame < interleaved.size() / 2; ++frame) {
            peaks.left = std::max(peaks.left, std::abs(interleaved[frame * 2]));
            peaks.right = std::max(peaks.right, std::abs(interleaved[frame * 2 + 1]));
        }
        return peaks;
    }

    /// <summary>
    /// A 1 s stereo clip whose channels differ (left 0.8, right 0.2), so the pan law is visible.
    /// </summary>
    std::shared_ptr<const pcm_buffer> make_unbalanced_stereo() {
        audio_format format = {};
        format.channels = 2;
        std::vector<f32> samples(static_cast<usize>(48000) * 2, 0.0f);
        for (usize frame = 0; frame < 48000; ++frame) {
            samples[frame * 2] = 0.8f;
            samples[frame * 2 + 1] = 0.2f;
        }
        return std::make_shared<const pcm_buffer>(format, std::move(samples));
    }

    /// <summary>
    /// A STREAMED clip whose bytes wear the WAV magic but hold no decodable chunks.
    /// </summary>
    audio_clip undecodable_streamed_clip() {
        std::vector<byte> bytes(64, byte{0});
        const char *riff = "RIFF";
        const char *wave = "WAVE";
        for (usize index = 0; index < 4; ++index) {
            bytes[index] = static_cast<byte>(riff[index]);
            bytes[8 + index] = static_cast<byte>(wave[index]);
        }
        audio_clip clip = {};
        clip.info.storage = clip_storage::STREAMED;
        clip.info.encoding = clip_encoding::WAV;
        clip.info.frameCount = 4800;
        clip.info.format.channels = 1;
        clip.encoded = std::make_shared<const std::vector<byte>>(std::move(bytes));
        return clip;
    }

    // RIFF + fmt + data chunk headers of the canonical WAV that wav_builder writes.
    constexpr usize WAV_HEADER_BYTES = 44;

    /// <summary>
    /// A cut WAV with the original length an older cook stored in its streamed header.
    /// </summary>
    audio_clip old_streamed_wav() {
        testing::wav_spec spec = {};
        spec.frameCount = 48000;
        std::vector<byte> bytes = testing::build_wav(spec);
        bytes.resize(WAV_HEADER_BYTES + 12000 * sizeof(f32));
        audio_clip clip = {};
        clip.info.storage = clip_storage::STREAMED;
        clip.info.encoding = clip_encoding::WAV;
        clip.info.frameCount = 48000;
        clip.info.format.channels = 1;
        clip.info.format.sampleRate = 48000;
        clip.encoded = std::make_shared<const std::vector<byte>>(std::move(bytes));
        return clip;
    }

    struct cut_mp3 {
        audio_clip clip = {};
        u64 playableFrames = 0;
        std::string seekFailure = {};
        std::string resumeWarning = {};
    };

    /// <summary>
    /// The Info tag still names the full tone, so a seek to its last frame reaches the decoder and fails.
    /// The first decode job reads the entire cut into the ring. Measure where it stops independently.
    /// </summary>
    cut_mp3 truncated_streamed_clip() {
        core::vfs::native_file_system files(testing::repo_asset("audio"), true);
        auto file = files.read_file("tone.mp3");
        CONJURE_REQUIRE_OK(file);
        auto &bytes = file.value();
        bytes.resize(bytes.size() / 2);
        const auto info = probe(bytes);
        CONJURE_REQUIRE_OK(info);
        const auto pcm = decode_to_pcm(bytes, {});
        CONJURE_REQUIRE_OK(pcm);
        const u64 playableFrames = pcm.value().frame_count();
        REQUIRE(playableFrames > 2 * testing::FRAME_FRAMES);
        REQUIRE(playableFrames < STREAM_RING_FRAMES);
        REQUIRE(info.value().frameCount > playableFrames + 1);
        REQUIRE(info.value().duration_seconds() < 0.9);

        // The engine clamps a seek beyond the clip to the last frame its header promises.
        const std::string failure = std::format("seek to frame {} failed", info.value().frameCount - 1);
        return {
          .clip = {.info = info.value(), .encoded = std::make_shared<const std::vector<byte>>(std::move(bytes))},
          .playableFrames = playableFrames,
          .seekFailure = failure,
          .resumeWarning = std::format("{}; continuing from frame {}", failure, playableFrames),
        };
    }

    /// <summary>
    /// Occupies every mixer slot with a stealable voice (a looping one-shot), so the next play()
    /// waits in PRIMING for a stolen slot.
    /// </summary>
    void fill_mixer_with_stealable_voices(audio_engine &engine) {
        const std::shared_ptr<const pcm_buffer> filler = testing::make_sine_pcm(440.0, 2.0, 0.01f);
        play_params fillerParams = {};
        fillerParams.loop = true;
        for (u32 index = 0; index < MAX_VOICES; ++index) {
            CAPTURE(index);
            CONJURE_REQUIRE_OK(engine.play(filler, fillerParams));
        }
        testing::step_frames(engine, 1);
    }

    /// <summary>
    /// Steps frames until the voice leaves PRIMING or 'maxFrames' ran; returns the count. The job system is drained
    /// before each frame, so the decode job the previous frame (or play()) scheduled has landed when the next frame
    /// looks for it. A frame count alone does not bound a wait on a worker: on a loaded machine the worker can miss
    /// any number of frames of a loop that does not wait for it (code sweep FT9). 'maxFrames' only stops a stream
    /// that never primes from hanging the run. REQUIREs that 'voice' names a voice the engine still reports.
    /// </summary>
    u32 step_until_primed(audio_engine &engine, core::jobs::job_system &jobs, voice_id voice, u32 maxFrames) {
        u32 frames = 0;
        CAPTURE(frames);
        while (true) {
            const std::optional<voice_info> info = engine.voice(voice);
            REQUIRE(info.has_value());
            if (info->state != voice_state::PRIMING || frames >= maxFrames) {
                return frames;
            }
            jobs.wait_idle();
            testing::step_frames(engine, 1);
            ++frames;
        }
    }

    /// <summary>
    /// The frames of a minute, and more than the frames between two tries to open a device while a null backend
    /// stands in (5 s): the search must have run once by then.
    /// </summary>
    constexpr u32 MINUTE_FRAMES = 3600;
    constexpr u32 SEARCH_FRAMES = 310;

    /// <summary>
    /// Null settings under which one failed restart, in the frame that sees the loss, is the last.
    /// </summary>
    audio_settings give_up_at_once_settings() {
        audio_settings settings = testing::null_settings();
        settings.recoveryBackoffSeconds = 0.0f;
        settings.maxRecoveryAttempts = 1;
        return settings;
    }

    /// <summary>
    /// Loses 'device' for good and steps until a null backend stands in for it. Every later start of the device
    /// fails too, until device.fail_next_starts(0). An engine with a job system needs a worker that is free.
    /// </summary>
    void lose_device(audio_engine &engine, null_backend &device) {
        device.fail_next_starts(std::numeric_limits<u32>::max());
        device.simulate_device_loss();
        testing::step_frames(engine, 1);
        if (engine.settings().jobs != nullptr) {
            engine.settings().jobs->wait_idle();
            testing::step_frames(engine, 1);
        }
        REQUIRE(engine.stats().fellBackToNull);
        REQUIRE(engine.null_backend_instance() != nullptr);
        REQUIRE(engine.null_backend_instance() != &device);
    }

    /// <summary>
    /// Runs frames until the device has taken over from the stand-in, or 'maxFrames' passed; returns the count.
    /// </summary>
    u32 step_until_device_returns(audio_engine &engine, u32 maxFrames) {
        u32 frames = 0;
        while (frames < maxFrames && engine.stats().fellBackToNull) {
            testing::step_frames(engine, 1);
            ++frames;
        }
        return frames;
    }

    /// <summary>
    /// Occupies the only worker of a running one-worker job system from construction until release(), so every job
    /// scheduled meanwhile stays queued: the late worker a loaded machine produces now and then, made certain. The
    /// destructor lets the worker go and then drains the whole queue, so no queued job outlives the object.
    /// </summary>
    class held_worker {
        private:
            core::jobs::job_system *mJobs = nullptr;
            core::jobs::job_handle mHolder = {};
            std::atomic<bool> mHeld = false;
            std::atomic<bool> mReleased = false;

        public:
            explicit held_worker(core::jobs::job_system &jobs) :
                mJobs(&jobs) {
                // With no worker the holding job would run inline and never return; with two, one stays free.
                REQUIRE(mJobs->worker_count() == 1);
                mHolder = mJobs->schedule([this]() {
                    mHeld.store(true, std::memory_order_release);
                    while (!mReleased.load(std::memory_order_acquire)) {
                        std::this_thread::yield();
                    }
                });
                while (!mHeld.load(std::memory_order_acquire)) {
                    std::this_thread::yield();
                }
            }

            ~held_worker() {
                // A job queued to call let_go() must not outlive the object, and an early REQUIRE can unwind past
                // one that is still queued: waiting for the holder alone could return while it waits for the worker.
                // wait_idle() from outside every job returns only once every queued job has run (code sweep FT9).
                let_go();
                mJobs->wait_idle();
            }

            held_worker(const held_worker &) = delete;
            held_worker &operator=(const held_worker &) = delete;
            held_worker(held_worker &&) = delete;
            held_worker &operator=(held_worker &&) = delete;

        public:
            /// <summary>
            /// Lets the worker go without waiting for it to leave the holding job. Safe from any thread, so a
            /// job queued behind others can call it: the worker then stays held until a thread runs that job.
            /// </summary>
            void let_go() noexcept {
                mReleased.store(true, std::memory_order_release);
            }

            /// <summary>
            /// Lets the worker go and waits until it left the holding job; the caller helps with queued jobs
            /// meanwhile, as job_system::wait does. A second call, or one after let_go(), returns once the
            /// holding job has finished.
            /// </summary>
            void release() {
                let_go();
                mJobs->wait(mHolder);
            }
    };
}

TEST_SUITE("audio/audio_engine") {

    /*-----------------------------------------------------------------------*/
    // Construction

    TEST_CASE("audio_engine - construction with NULL_BACKEND is headless and never fails") {
        testing::log_capture logs = {};
        audio_engine engine(testing::null_settings());
        CHECK(engine.backend_kind() == audio_backend_kind::NULL_BACKEND);
        CHECK(engine.null_backend_instance() != nullptr);
        CHECK(engine.last_backend_error() == nullptr);
        CHECK_FALSE(engine.stats().fellBackToNull);
        CHECK(engine.output_format().sampleRate == 48000);
        CHECK(engine.output_format().channels == MIX_CHANNELS);
        CHECK(engine.stats().deviceState == device_state::RUNNING);
        CHECK(engine.active_voice_count() == 0);
        CHECK(engine.finished_voices().empty());
        CHECK(engine.settings().backend == audio_backend_kind::NULL_BACKEND);
        const core::result<std::vector<audio_device_info>> devices = engine.enumerate_devices();
        CONJURE_REQUIRE_OK(devices);
        CHECK(devices.value().size() == 1);
        CHECK(logs.contains(core::log_level::INFO, "audio engine ready"));
    }

    TEST_CASE("audio_engine - AUTO resolves to a concrete backend and falls back to null without an error") {
        testing::log_capture logs = {};
        audio_settings settings = {};
        settings.backend = audio_backend_kind::AUTO;
        audio_engine engine(settings);
        CHECK(engine.backend_kind() != audio_backend_kind::AUTO);
        if (engine.backend_kind() == audio_backend_kind::NULL_BACKEND) {
            CHECK(engine.stats().fellBackToNull);
            CHECK(engine.last_backend_error() != nullptr);
            CHECK(engine.null_backend_instance() != nullptr);
        } else {
            CHECK(engine.backend_kind() == audio_backend_kind::MINIAUDIO);
            CHECK_FALSE(engine.stats().fellBackToNull);
            CHECK(engine.null_backend_instance() == nullptr);
        }
        engine.update(testing::FRAME_SECONDS);
        engine.end_frame();
    }

    TEST_CASE("audio_engine - invalid settings construct on null with last_backend_error INVALID_SETTINGS") {
        testing::log_capture logs = {};
        logs.allow_errors();
        audio_settings settings = {};
        settings.backend = audio_backend_kind::AUTO;
        settings.sampleRate = 12;
        CONJURE_CHECK_ERROR(settings.validate(), audio_error::INVALID_SETTINGS);
        audio_engine engine(settings);
        CHECK(engine.backend_kind() == audio_backend_kind::NULL_BACKEND);
        REQUIRE(engine.last_backend_error() != nullptr);
        CHECK(engine.last_backend_error()->is(audio_error::INVALID_SETTINGS));
        CHECK(engine.output_format().sampleRate == MIN_SAMPLE_RATE);
        CHECK(logs.contains(core::log_level::ERR, "invalid audio settings"));
        engine.update(testing::FRAME_SECONDS);
        engine.end_frame();
    }

    TEST_CASE("audio_settings - validate rejects every documented problem") {
        audio_settings settings = testing::null_settings();
        CONJURE_CHECK_OK(settings.validate());
        settings.periodFrames = 0;
        CONJURE_CHECK_ERROR(settings.validate(), audio_error::INVALID_SETTINGS);
        settings = testing::null_settings();
        settings.sampleRate = MAX_SAMPLE_RATE + 1;
        CONJURE_CHECK_ERROR(settings.validate(), audio_error::INVALID_SETTINGS);
        settings = testing::null_settings();
        settings.dopplerFactor = -1.0f;
        CONJURE_CHECK_ERROR(settings.validate(), audio_error::INVALID_SETTINGS);
        settings = testing::null_settings();
        settings.speedOfSound = std::numeric_limits<f32>::quiet_NaN();
        CONJURE_CHECK_ERROR(settings.validate(), audio_error::INVALID_SETTINGS);

        settings = testing::null_settings();
        group_desc unnamed = {};
        settings.groups = {unnamed};
        CONJURE_CHECK_ERROR(settings.validate(), audio_error::INVALID_SETTINGS);

        group_desc music = {};
        music.name = core::string_id("Music");
        settings.groups = {music, music};
        CONJURE_CHECK_ERROR(settings.validate(), audio_error::INVALID_SETTINGS);

        group_desc orphan = {};
        orphan.name = core::string_id("Orphan");
        orphan.parentName = core::string_id("Missing");
        settings.groups = {orphan};
        CONJURE_CHECK_ERROR(settings.validate(), audio_error::INVALID_SETTINGS);

        group_desc first = {};
        first.name = core::string_id("A");
        first.parentName = core::string_id("B");
        group_desc second = {};
        second.name = core::string_id("B");
        second.parentName = core::string_id("A");
        settings.groups = {first, second};
        CONJURE_CHECK_ERROR(settings.validate(), audio_error::INVALID_SETTINGS);

        settings.groups.clear();
        for (u32 index = 0; index < MAX_GROUPS; ++index) {
            group_desc desc = {};
            desc.name = core::string_id("g" + std::to_string(index));
            settings.groups.push_back(desc);
        }
        CONJURE_CHECK_ERROR(settings.validate(), audio_error::INVALID_SETTINGS);
    }

    TEST_CASE("audio_engine - new project groups resolve parents in either order and refuse a bad tree intact") {
        auto settings = testing::null_settings();
        settings.groups = {{.name = core::string_id::intern("Old")}};
        audio_engine engine(settings);
        const auto old = engine.find_group(settings.groups[0].name);
        REQUIRE(old.is_valid());
        CONJURE_REQUIRE_OK(engine.replace_project_groups(settings.groups));
        CHECK(engine.find_group(settings.groups[0].name) == old);
        const auto music = core::string_id::intern("Music");
        const auto lead = core::string_id::intern("Lead");
        CONJURE_REQUIRE_OK(engine.replace_project_groups({
          {.name = lead, .parentName = music, .gain = 0.5f}, {.name = music, .gain = 0.5f}
        }));
        CHECK_FALSE(engine.group(old).has_value());
        const auto id = engine.find_group(lead);
        REQUIRE(engine.group(id).has_value());
        CHECK(engine.group(id)->effectiveGain == doctest::Approx(0.25));
        CHECK_FALSE(engine.replace_project_groups({{.name = lead, .parentName = lead}}).has_value());
        CHECK(engine.find_group(lead) == id);
        CHECK(engine.group(id)->effectiveGain == doctest::Approx(0.25));
        CONJURE_REQUIRE_OK(engine.replace_project_groups({}));
        CHECK_FALSE(engine.find_group(lead).is_valid());
    }

    TEST_CASE("audio_engine - select_device restarts the null backend and keeps playing") {
        testing::log_capture logs = {};
        audio_engine engine(testing::null_settings());
        const core::result<voice_id> voice = engine.play(testing::make_sine_pcm(440.0, 1.0), retained(true));
        CONJURE_REQUIRE_OK(voice);
        testing::step_frames(engine, 2);
        CONJURE_REQUIRE_OK(engine.select_device("Null Output"));
        CHECK(engine.settings().deviceName == "Null Output");
        CHECK(engine.stats().deviceRestarts == 1);
        testing::step_frames(engine, 2);
        CHECK(engine.is_playing(voice.value()));
        CHECK(engine.stats().deviceState == device_state::RUNNING);
    }

    TEST_CASE("audio_engine - select_device keeps the previous device when the new one fails to start") {
        testing::log_capture logs = {};
        audio_engine engine(testing::null_settings());
        const core::result<voice_id> voice = engine.play(testing::make_sine_pcm(440.0, 1.0), retained(true));
        CONJURE_REQUIRE_OK(voice);
        testing::step_frames(engine, 2);
        null_backend *const backend = engine.null_backend_instance();
        backend->fail_next_starts(1);

        CONJURE_CHECK_ERROR(engine.select_device("Other"), audio_error::DEVICE_START_FAILED);
        CHECK(engine.settings().deviceName.empty());
        CHECK(engine.last_backend_error() == nullptr);
        CHECK_FALSE(engine.stats().fellBackToNull);
        CHECK(engine.stats().deviceRestarts == 0);
        CHECK(engine.null_backend_instance() == backend);

        const u64 cursor = engine.voice(voice.value())->cursorFrames;
        testing::step_frames(engine, 2);
        CHECK(engine.is_playing(voice.value()));
        CHECK(engine.voice(voice.value())->cursorFrames == cursor + 2 * testing::FRAME_FRAMES);
        CHECK(engine.stats().deviceState == device_state::RUNNING);
    }

    TEST_CASE("audio_engine - select_device falls back to null with last_backend_error when no device starts") {
        testing::log_capture logs = {};
        audio_engine engine(testing::null_settings());
        const core::result<voice_id> voice = engine.play(testing::make_sine_pcm(440.0, 1.0), retained(true));
        CONJURE_REQUIRE_OK(voice);
        testing::step_frames(engine, 2);
        engine.null_backend_instance()->fail_next_starts(2);

        CONJURE_CHECK_ERROR(engine.select_device("Other"), audio_error::DEVICE_START_FAILED);
        CHECK(engine.backend_kind() == audio_backend_kind::NULL_BACKEND);
        CHECK(engine.stats().fellBackToNull);
        REQUIRE(engine.last_backend_error() != nullptr);
        CHECK(engine.last_backend_error()->is(audio_error::DEVICE_START_FAILED));
        REQUIRE(engine.null_backend_instance() != nullptr);
        CHECK(logs.contains(core::log_level::WARN, "could not be restored"));

        const u64 cursor = engine.voice(voice.value())->cursorFrames;
        testing::step_frames(engine, 2);
        CHECK(engine.is_playing(voice.value()));
        CHECK(engine.voice(voice.value())->cursorFrames == cursor + 2 * testing::FRAME_FRAMES);
        CHECK(engine.stats().deviceState == device_state::RUNNING);
    }

    /*-----------------------------------------------------------------------*/
    // Playback lifecycle

    TEST_CASE("audio_engine - play records clip, gain and state in null_backend_stats and is_playing is immediate") {
        testing::log_capture logs = {};
        audio_engine engine(testing::null_settings());
        play_params params = {};
        params.volume = 0.5f;
        params.retain = true;
        const core::result<voice_id> voice = engine.play(testing::make_sine_pcm(440.0, 1.0), params);
        CONJURE_REQUIRE_OK(voice);
        CHECK(engine.is_valid(voice.value()));
        CHECK(engine.is_playing(voice.value()));
        CHECK(engine.active_voice_count() == 1);
        const std::optional<voice_info> info = engine.voice(voice.value());
        REQUIRE(info.has_value());
        CHECK(info->state == voice_state::PLAYING);
        CHECK(info->volume == doctest::Approx(0.5));
        CHECK(info->clipFrames == 48000);
        CHECK(info->retain);

        testing::step_frames(engine, 1);
        const null_voice_stats &slot = testing::slot_stats(engine, 0);
        CHECK(slot.state == voice_state::PLAYING);
        CHECK(slot.gain == doctest::Approx(0.5));
        CHECK(slot.cursorFrames == 800);
        CHECK(slot.step == doctest::Approx(1.0));
        CHECK(engine.stats().activeVoices == 1);
        CHECK(engine.stats().peakVoices == 1);
        CHECK(engine.stats().commandsSent >= 1);
    }

    TEST_CASE("audio_engine - play rejects empty buffers and invalid clips") {
        testing::log_capture logs = {};
        audio_engine engine(testing::null_settings());
        CONJURE_CHECK_ERROR(engine.play(std::shared_ptr<const pcm_buffer>(), play_params{}), audio_error::INVALID_CLIP);
        audio_format format = {};
        CONJURE_CHECK_ERROR(
          engine.play(std::make_shared<const pcm_buffer>(format, std::vector<f32>{}), play_params{}),
          audio_error::INVALID_CLIP
        );
        audio_clip broken = {};
        broken.info.frameCount = 10;
        CONJURE_CHECK_ERROR(engine.play(broken, play_params{}), audio_error::INVALID_CLIP);
        CHECK(engine.active_voice_count() == 0);
    }

    TEST_CASE("audio_engine - play from an asset_ref needs a loaded clip") {
        testing::log_capture logs = {};
        audio_engine engine(testing::null_settings());
        const assets::asset_ref<audio_clip> unbound = {};
        CONJURE_CHECK_ERROR(engine.play(unbound, play_params{}), audio_error::CLIP_NOT_LOADED);

        assets::asset_slot slot = {};
        audio_clip clip = make_pcm_clip(testing::make_sine_pcm(440.0, 0.1));
        slot.object.store(&clip, std::memory_order_release);
        slot.version.store(7, std::memory_order_release);
        slot.state.store(assets::asset_state::LOADED, std::memory_order_release);
        const assets::asset_ref<audio_clip> bound(core::uuid::generate(), &slot);
        const core::result<voice_id> voice = engine.play(bound, retained());
        CONJURE_REQUIRE_OK(voice);
        CHECK(engine.voice(voice.value())->clipVersion == 7);
        CHECK(engine.is_playing(voice.value()));
        slot.object.store(nullptr, std::memory_order_release);
    }

    TEST_CASE("audio_engine - a 0.5 s clip finishes after 0.5 s of updates and appears in finished_voices once") {
        testing::log_capture logs = {};
        audio_engine engine(testing::null_settings());
        const core::result<voice_id> voice = engine.play(testing::make_sine_pcm(440.0, 0.5), retained());
        CONJURE_REQUIRE_OK(voice);
        u32 reports = 0;
        for (u32 frame = 0; frame < 29; ++frame) {
            engine.update(testing::FRAME_SECONDS);
            engine.end_frame();
            reports += static_cast<u32>(engine.finished_voices().size());
        }
        CHECK(engine.is_playing(voice.value()));
        CHECK(reports == 0);

        engine.update(testing::FRAME_SECONDS);
        engine.end_frame();
        REQUIRE(engine.finished_voices().size() == 1);
        CHECK(engine.finished_voices()[0] == voice.value());
        CHECK_FALSE(engine.is_playing(voice.value()));
        CHECK(engine.voice(voice.value())->state == voice_state::FINISHED);
        CHECK(engine.voice(voice.value())->cursorFrames == 24000);

        engine.update(testing::FRAME_SECONDS);
        engine.end_frame();
        CHECK(engine.finished_voices().empty());
        CHECK(engine.is_valid(voice.value()));   // retained: stays until release
    }

    TEST_CASE("audio_engine - a one-shot slot is FREE after end_frame and its id invalid") {
        testing::log_capture logs = {};
        audio_engine engine(testing::null_settings());
        const core::result<voice_id> voice = engine.play(testing::make_sine_pcm(440.0, 0.1), play_params{});
        CONJURE_REQUIRE_OK(voice);
        CHECK_FALSE(engine.voice(voice.value())->retain);
        const u32 frames = testing::step_until_ended(engine, voice.value(), 20);
        CHECK(frames == 6);
        CHECK_FALSE(engine.is_valid(voice.value()));
        CHECK_FALSE(engine.voice(voice.value()).has_value());
        CHECK(engine.active_voice_count() == 0);
        testing::step_frames(engine, 1);
        CHECK(testing::slot_stats(engine, 0).state == voice_state::FINISHED);   // mixer slot idle until reuse
        const core::result<voice_id> next = engine.play(testing::make_sine_pcm(440.0, 0.1), retained());
        CONJURE_REQUIRE_OK(next);
        CHECK(next.value() != voice.value());
        testing::step_frames(engine, 1);
        CHECK(testing::slot_stats(engine, 0).state == voice_state::PLAYING);
        engine.release(next.value());
    }

    TEST_CASE("audio_engine - a retained voice stays FINISHED until release") {
        testing::log_capture logs = {};
        audio_engine engine(testing::null_settings());
        const core::result<voice_id> voice = engine.play(testing::make_sine_pcm(440.0, 0.05), retained());
        CONJURE_REQUIRE_OK(voice);
        testing::step_until_ended(engine, voice.value(), 20);
        testing::step_frames(engine, 5);
        CHECK(engine.is_valid(voice.value()));
        CHECK(engine.voice(voice.value())->state == voice_state::FINISHED);
        engine.release(voice.value());
        CHECK_FALSE(engine.is_valid(voice.value()));
        engine.release(voice.value());   // idempotent on a stale id
#if !CONJURE_DISTRIBUTION
        CHECK(logs.contains(core::log_level::TRACE, "invalid voice"));
#endif
    }

    TEST_CASE("audio_engine - release on a playing voice stops it and erases it at the acknowledgement") {
        testing::log_capture logs = {};
        audio_engine engine(testing::null_settings());
        const core::result<voice_id> voice = engine.play(testing::make_sine_pcm(440.0, 1.0), retained(true));
        CONJURE_REQUIRE_OK(voice);
        testing::step_frames(engine, 1);
        engine.release(voice.value());
        CHECK(engine.is_valid(voice.value()));
        CHECK_FALSE(engine.is_playing(voice.value()));
        engine.update(testing::FRAME_SECONDS);
        engine.end_frame();
        CHECK_FALSE(engine.is_valid(voice.value()));
        CHECK(engine.finished_voices().size() == 1);
        CHECK(engine.active_voice_count() == 0);
    }

    TEST_CASE("audio_engine - loop wraps, counts LOOPED and keeps the cursor inside the clip") {
        testing::log_capture logs = {};
        audio_engine engine(testing::null_settings());
        const core::result<voice_id> voice = engine.play(testing::make_sine_pcm(440.0, 0.1), retained(true));
        CONJURE_REQUIRE_OK(voice);
        testing::step_frames(engine, 30);   // 0.5 s over a 0.1 s clip
        CHECK(engine.is_playing(voice.value()));
        CHECK(engine.stats().loops >= 4);
        CHECK(engine.voice(voice.value())->cursorFrames < 4800);
        CHECK(testing::slot_stats(engine, 0).loop);
        engine.set_loop(voice.value(), false);
        testing::step_frames(engine, 7);
        CHECK_FALSE(engine.is_playing(voice.value()));
    }

    TEST_CASE("audio_engine - stop ramps over 5 ms without a sample jump") {
        testing::log_capture logs = {};
        audio_engine engine(testing::null_settings());
        null_backend &backend = *engine.null_backend_instance();
        const core::result<voice_id> voice = engine.play(testing::make_sine_pcm(100.0, 1.0, 0.5f, 2), retained(true));
        CONJURE_REQUIRE_OK(voice);
        testing::step_frames(engine, 2);
        backend.set_capture_frames(1600);
        engine.stop(voice.value());
        CHECK_FALSE(engine.is_playing(voice.value()));
        CHECK(engine.voice(voice.value())->state == voice_state::STOPPING);
        engine.update(testing::FRAME_SECONDS);
        engine.end_frame();
        CHECK(engine.voice(voice.value())->state == voice_state::STOPPED);
        CHECK(engine.finished_voices().size() == 1);
        testing::step_frames(engine, 1);
        CHECK(testing::largest_step(backend.captured(), 2, 0) < 0.1f);
        CHECK(testing::peak_of(backend.captured()) > 0.1f);   // the ramp is audible, not an instant cut
        const std::span<const f32> tail = backend.captured().subspan(backend.captured().size() - 200);
        CHECK(testing::peak_of(tail) == doctest::Approx(0.0));
        CHECK(engine.finished_voices().empty());
        engine.stop(voice.value());   // already ended: no-op
    }

    TEST_CASE("audio_engine - stop_all ends every voice") {
        testing::log_capture logs = {};
        audio_engine engine(testing::null_settings());
        for (u32 index = 0; index < 10; ++index) {
            CONJURE_REQUIRE_OK(engine.play(testing::make_sine_pcm(440.0, 1.0), retained(true)));
        }
        testing::step_frames(engine, 1);
        engine.stop_all();
        testing::step_frames(engine, 2);
        CHECK(engine.active_voice_count() == 0);
        CHECK(engine.stats().activeVoices == 0);
    }

    TEST_CASE("audio_engine - pause and resume freeze and continue the cursor") {
        testing::log_capture logs = {};
        audio_engine engine(testing::null_settings());
        const core::result<voice_id> voice = engine.play(testing::make_sine_pcm(440.0, 1.0), retained());
        CONJURE_REQUIRE_OK(voice);
        testing::step_frames(engine, 2);
        const u64 cursor = engine.voice(voice.value())->cursorFrames;
        CHECK(cursor == 1600);
        engine.pause(voice.value());
        CHECK(engine.is_playing(voice.value()));
        CHECK(engine.voice(voice.value())->state == voice_state::PAUSED);
        testing::step_frames(engine, 5);
        CHECK(engine.voice(voice.value())->cursorFrames == cursor + 240);
        CHECK(testing::slot_stats(engine, 0).state == voice_state::PAUSED);
        engine.pause(voice.value());   // idempotent
        engine.resume(voice.value());
        testing::step_frames(engine, 1);
        CHECK(engine.voice(voice.value())->state == voice_state::PLAYING);
        CHECK(engine.voice(voice.value())->cursorFrames == cursor + 240 + 800);
        engine.resume(voice.value());   // idempotent
    }

    TEST_CASE("audio_engine - startPaused begins in PAUSED") {
        testing::log_capture logs = {};
        audio_engine engine(testing::null_settings());
        play_params params = retained();
        params.startPaused = true;
        const core::result<voice_id> voice = engine.play(testing::make_sine_pcm(440.0, 1.0), params);
        CONJURE_REQUIRE_OK(voice);
        CHECK(engine.is_playing(voice.value()));
        testing::step_frames(engine, 2);
        CHECK(engine.voice(voice.value())->state == voice_state::PAUSED);
        CHECK(engine.voice(voice.value())->cursorFrames == 0);
        engine.resume(voice.value());
        testing::step_frames(engine, 1);
        CHECK(engine.voice(voice.value())->cursorFrames == 800);
    }

    TEST_CASE("audio_engine - seek moves the cursor and startSeconds seeks before start") {
        testing::log_capture logs = {};
        audio_engine engine(testing::null_settings());
        const core::result<voice_id> voice = engine.play(testing::make_sine_pcm(440.0, 1.0), retained());
        CONJURE_REQUIRE_OK(voice);
        engine.seek(voice.value(), 0.5);
        testing::step_frames(engine, 1);
        CHECK(engine.voice(voice.value())->cursorFrames == 24000 + 800);
        engine.seek(voice.value(), 99.0);   // clamped to the last frame
        testing::step_frames(engine, 1);
        CHECK_FALSE(engine.is_playing(voice.value()));

        play_params params = retained();
        params.startSeconds = 0.75;
        const core::result<voice_id> late = engine.play(testing::make_sine_pcm(440.0, 1.0), params);
        CONJURE_REQUIRE_OK(late);
        CHECK(engine.voice(late.value())->cursorFrames == 36000);
        testing::step_frames(engine, 1);
        CHECK(engine.voice(late.value())->cursorFrames == 36800);
    }

    /*-----------------------------------------------------------------------*/
    // Setters

    TEST_CASE("audio_engine - set_volume changes the gain the mixer sees and clamps") {
        testing::log_capture logs = {};
        audio_engine engine(testing::null_settings());
        const core::result<voice_id> voice = engine.play(testing::make_sine_pcm(440.0, 1.0), retained(true));
        CONJURE_REQUIRE_OK(voice);
        engine.set_volume(voice.value(), 0.25f);
        testing::step_frames(engine, 2);
        CHECK(testing::slot_stats(engine, 0).gain == doctest::Approx(0.25));
        CHECK(engine.voice(voice.value())->volume == doctest::Approx(0.25));
        engine.set_volume(voice.value(), 9.0f);
        testing::step_frames(engine, 2);
        CHECK(testing::slot_stats(engine, 0).gain == doctest::Approx(2.0));
        CHECK(engine.voice(voice.value())->effectiveGain == doctest::Approx(2.0));
    }

    TEST_CASE("audio_engine - pitch 2 finishes in half the time") {
        testing::log_capture logs = {};
        audio_engine engine(testing::null_settings());
        const core::result<voice_id> normal = engine.play(testing::make_sine_pcm(440.0, 0.5), retained());
        const core::result<voice_id> fast = engine.play(testing::make_sine_pcm(440.0, 0.5), retained());
        CONJURE_REQUIRE_OK(normal);
        CONJURE_REQUIRE_OK(fast);
        engine.set_pitch(fast.value(), 2.0f);
        const u32 fastFrames = testing::step_until_ended(engine, fast.value(), 60);
        CHECK(fastFrames == 15);
        CHECK(engine.is_playing(normal.value()));
        const u32 normalFrames = fastFrames + testing::step_until_ended(engine, normal.value(), 60);
        CHECK(normalFrames == 30);
        CHECK(engine.voice(fast.value())->pitch == doctest::Approx(2.0));
        CHECK(testing::slot_stats(engine, 1).step == doctest::Approx(2.0));
    }

    TEST_CASE("audio_engine - pitch follows the clip rate: a 24 kHz clip steps at 0.5") {
        testing::log_capture logs = {};
        audio_engine engine(testing::null_settings());
        const std::shared_ptr<const pcm_buffer> lowRate = testing::make_sine_pcm(440.0, 0.5, 0.5f, 1, 24000);
        const core::result<voice_id> voice = engine.play(lowRate, retained());
        CONJURE_REQUIRE_OK(voice);
        testing::step_frames(engine, 1);
        CHECK(testing::slot_stats(engine, 0).step == doctest::Approx(0.5));
        CHECK(engine.voice(voice.value())->cursorFrames == 400);
        CHECK(testing::step_until_ended(engine, voice.value(), 60) == 29);
    }

    TEST_CASE("audio_engine - set_pan hard left silences the right channel") {
        testing::log_capture logs = {};
        audio_engine engine(testing::null_settings());
        null_backend &backend = *engine.null_backend_instance();
        const core::result<voice_id> voice = engine.play(testing::make_sine_pcm(440.0, 1.0), retained(true));
        CONJURE_REQUIRE_OK(voice);
        engine.set_pan(voice.value(), -1.0f);
        testing::step_frames(engine, 2);
        backend.set_capture_frames(800);
        testing::step_frames(engine, 1);
        f32 leftPeak = 0.0f;
        f32 rightPeak = 0.0f;
        const std::span<const f32> captured = backend.captured();
        for (usize frame = 0; frame < captured.size() / 2; ++frame) {
            leftPeak = std::max(leftPeak, std::abs(captured[frame * 2]));
            rightPeak = std::max(rightPeak, std::abs(captured[frame * 2 + 1]));
        }
        CHECK(leftPeak == doctest::Approx(0.5).epsilon(0.01));
        CHECK(rightPeak == doctest::Approx(0.0).epsilon(1.0e-4));
        CHECK(testing::slot_stats(engine, 0).pan == doctest::Approx(-1.0));
    }

    TEST_CASE("audio_engine - a 3D voice at maxDistance renders at the attenuation floor and at 0 at full gain") {
        testing::log_capture logs = {};
        audio_engine engine(testing::null_settings());
        play_params params = retained(true);
        params.spatial = true;
        params.minDistance = 1.0f;
        params.maxDistance = 100.0f;
        params.attenuation = attenuation_model::INVERSE;
        const core::result<voice_id> voice = engine.play(testing::make_sine_pcm(440.0, 1.0), params);
        CONJURE_REQUIRE_OK(voice);
        testing::step_frames(engine, 2);
        CHECK(testing::slot_stats(engine, 0).gain == doctest::Approx(1.0));   // defaults to the listener position

        engine.set_position(voice.value(), math::vec3(0.0f, 0.0f, -100.0f));
        testing::step_frames(engine, 3);
        CHECK(testing::slot_stats(engine, 0).gain == doctest::Approx(0.01));
        CHECK(engine.voice(voice.value())->effectiveGain == doctest::Approx(0.01));

        engine.set_position(voice.value(), math::vec3(0.0f, 0.0f, -5000.0f));
        testing::step_frames(engine, 3);
        CHECK(testing::slot_stats(engine, 0).gain == doctest::Approx(0.01));

        engine.set_position(voice.value(), math::vec3(0.0f));
        testing::step_frames(engine, 3);
        CHECK(testing::slot_stats(engine, 0).gain == doctest::Approx(1.0));

        engine.set_position(voice.value(), math::vec3(10.0f, 0.0f, 0.0f));
        testing::step_frames(engine, 3);
        CHECK(testing::slot_stats(engine, 0).pan == doctest::Approx(1.0));
        CHECK(testing::slot_stats(engine, 0).gain == doctest::Approx(0.1));
    }

    TEST_CASE("audio_engine - set_positions equals individual set_position calls") {
        testing::log_capture logs = {};
        audio_engine engine(testing::null_settings());
        play_params params = retained(true);
        params.spatial = true;
        const core::result<voice_id> first = engine.play(testing::make_sine_pcm(440.0, 1.0), params);
        const core::result<voice_id> second = engine.play(testing::make_sine_pcm(440.0, 1.0), params);
        CONJURE_REQUIRE_OK(first);
        CONJURE_REQUIRE_OK(second);
        engine.set_position(first.value(), math::vec3(0.0f, 0.0f, -10.0f));
        voice_transform transform = {};
        transform.voice = second.value();
        transform.position = math::vec3(0.0f, 0.0f, -10.0f);
        const std::vector<voice_transform> transforms = {transform};
        engine.set_positions(transforms);
        testing::step_frames(engine, 3);
        const f64 secondGain = static_cast<f64>(testing::slot_stats(engine, 1).gain);
        CHECK(testing::slot_stats(engine, 0).gain == doctest::Approx(secondGain));
        CHECK(testing::slot_stats(engine, 0).gain == doctest::Approx(0.1));
    }

    TEST_CASE("audio_engine - set_attenuation and apply_params change the model") {
        testing::log_capture logs = {};
        audio_engine engine(testing::null_settings());
        play_params params = retained(true);
        params.spatial = true;
        const core::result<voice_id> voice = engine.play(testing::make_sine_pcm(440.0, 1.0), params);
        CONJURE_REQUIRE_OK(voice);
        engine.set_position(voice.value(), math::vec3(0.0f, 0.0f, -50.5f));
        attenuation_params linear = {};
        linear.model = attenuation_model::LINEAR;
        engine.set_attenuation(voice.value(), linear);
        testing::step_frames(engine, 3);
        CHECK(testing::slot_stats(engine, 0).gain == doctest::Approx(0.5));

        play_params replacement = params;
        replacement.attenuation = attenuation_model::NONE;
        replacement.volume = 0.5f;
        replacement.pitch = 0.5f;
        engine.apply_params(voice.value(), replacement);
        testing::step_frames(engine, 3);
        CHECK(testing::slot_stats(engine, 0).gain == doctest::Approx(0.5));
        CHECK(testing::slot_stats(engine, 0).step == doctest::Approx(0.5));
        CHECK(engine.voice(voice.value())->spatial);

        engine.set_spatial(voice.value(), false);
        testing::step_frames(engine, 3);
        CHECK_FALSE(engine.voice(voice.value())->spatial);
        CHECK(testing::slot_stats(engine, 0).pan == doctest::Approx(0.0));
    }

    TEST_CASE("audio_engine - only a pending Play can keep a manual fade without a voice") {
        audio_engine engine(testing::null_settings());
        constexpr u64 ENTITY = 123;
        audio_source source = {};
        source.playOnStart = false;
        bool pending = false;
        bool follows = false;
        SUBCASE("waiting to replay a source that already played once") {
            pending = true;
            follows = true;
            source.handle.flags = source_handle::FLAG_STARTED_ONCE;
            source.playbackRequest = audio_playback_request::PLAY;
        }
        SUBCASE("a fade already playing belongs only to that voice") {
            const auto previous = engine.play(testing::make_sine_pcm(440.0, 1.0), retained());
            CONJURE_REQUIRE_OK(previous);
            source.handle.voice = previous.value();
            pending = true;
        }
        SUBCASE("no Play at all") {}
        engine.fade_source(ENTITY, source, 0.25f, 0.1f);
        if (source.handle.voice.is_valid()) {
            engine.release(source.handle.voice);
            source.handle.voice = {};
        }
        source.playbackRequest = audio_playback_request::NONE;
        engine.sync_source_fade(ENTITY, source, pending);
        CHECK(source.volume == 1.0f);

        const auto voice = engine.play(testing::make_sine_pcm(440.0, 1.0), retained());
        CONJURE_REQUIRE_OK(voice);
        source.handle.voice = voice.value();
        engine.sync_source_fade(ENTITY, source);
        testing::step_frames(engine, 12);
        engine.sync_source_fade(ENTITY, source);
        CHECK(source.volume == (follows ? 0.25f : 1.0f));
    }

    TEST_CASE("audio_engine - apply_source applies every authored field of a component at once") {
        testing::log_capture logs = {};
        audio_settings settings = testing::null_settings();
        group_desc music = {};
        music.name = core::string_id("Music");
        music.gain = 0.5f;
        settings.groups.push_back(music);
        audio_engine engine(settings);
        const group_id musicGroup = engine.find_group(core::string_id("Music"));
        REQUIRE(musicGroup.is_valid());

        play_params params = retained(true);
        params.spatial = true;
        const core::result<voice_id> voice = engine.play(testing::make_sine_pcm(440.0, 1.0), params);
        CONJURE_REQUIRE_OK(voice);
        engine.set_position(voice.value(), math::vec3(0.0f, 0.0f, -50.5f));
        testing::step_frames(engine, 3);

        audio_source source = {};
        source.volume = 0.5f;
        source.pitch = 0.5f;
        source.loop = false;
        source.spatial = false;
        source.group = core::string_id("Music");
        source.attenuation = attenuation_model::NONE;
        engine.apply_source(voice.value(), source, engine.find_group(source.group));
        testing::step_frames(engine, 3);

        const std::optional<voice_info> info = engine.voice(voice.value());
        REQUIRE(info.has_value());
        CHECK(info->volume == doctest::Approx(0.5));
        CHECK(info->pitch == doctest::Approx(0.5));
        CHECK_FALSE(info->loop);
        CHECK_FALSE(info->spatial);
        CHECK(info->group == musicGroup);
        CHECK(info->retain);
        // The slot carries the voice gain (0.5, no attenuation) and its group; the group gain (0.5)
        // is applied by the mixer from the group table.
        CHECK(testing::slot_stats(engine, 0).gain == doctest::Approx(0.5));
        CHECK(testing::slot_stats(engine, 0).step == doctest::Approx(0.5));
        CHECK(testing::slot_stats(engine, 0).groupIndex == musicGroup.index);
        CHECK_FALSE(testing::slot_stats(engine, 0).loop);

        // The null name resolves to MASTER; an invalid group leaves the voice's group unchanged.
        source.group = {};
        engine.apply_source(voice.value(), source, engine.find_group(source.group));
        testing::step_frames(engine, 1);
        CHECK(engine.voice(voice.value())->group == MASTER_GROUP);
        engine.apply_source(voice.value(), source, group_id{});
        testing::step_frames(engine, 1);
        CHECK(engine.voice(voice.value())->group == MASTER_GROUP);

        // A stale id is a no-op with a TRACE.
        engine.stop(voice.value(), 0.0f);
        engine.release(voice.value());
        testing::step_frames(engine, 3);
#if !CONJURE_DISTRIBUTION
        const usize tracesBefore = logs.count(core::log_level::TRACE);
#endif
        engine.apply_source(voice.value(), source, MASTER_GROUP);
#if !CONJURE_DISTRIBUTION
        CHECK(logs.count(core::log_level::TRACE) > tracesBefore);
#endif
    }

    TEST_CASE("audio_engine - Doppler changes the step when enabled") {
        testing::log_capture logs = {};
        audio_settings settings = testing::null_settings();
        settings.dopplerFactor = 1.0f;
        audio_engine engine(settings);
        play_params params = retained(true);
        params.spatial = true;
        const core::result<voice_id> voice = engine.play(testing::make_sine_pcm(440.0, 1.0), params);
        CONJURE_REQUIRE_OK(voice);
        engine.set_position(voice.value(), math::vec3(0.0f, 0.0f, -10.0f), math::vec3(0.0f, 0.0f, 34.3f));
        testing::step_frames(engine, 3);
        CHECK(testing::slot_stats(engine, 0).step == doctest::Approx(1.0 / 0.9).epsilon(1.0e-3));
    }

    TEST_CASE("audio_engine - listener gain scales everything") {
        testing::log_capture logs = {};
        audio_engine engine(testing::null_settings());
        const core::result<voice_id> flat = engine.play(testing::make_sine_pcm(440.0, 1.0), retained(true));
        play_params spatialParams = retained(true);
        spatialParams.spatial = true;
        const core::result<voice_id> spatial = engine.play(testing::make_sine_pcm(440.0, 1.0), spatialParams);
        CONJURE_REQUIRE_OK(flat);
        CONJURE_REQUIRE_OK(spatial);
        listener_state listener = {};
        listener.gain = 0.5f;
        engine.set_listener(listener);
        CHECK(engine.listener().gain == doctest::Approx(0.5));
        testing::step_frames(engine, 3);
        CHECK(testing::slot_stats(engine, 0).gain == doctest::Approx(0.5));
        CHECK(testing::slot_stats(engine, 1).gain == doctest::Approx(0.5));
        CHECK(engine.null_backend_instance()->stats().listener.gain == doctest::Approx(0.5));
    }

    TEST_CASE("audio_engine - set_paused renders zeros and holds cursors") {
        testing::log_capture logs = {};
        audio_engine engine(testing::null_settings());
        null_backend &backend = *engine.null_backend_instance();
        const core::result<voice_id> voice = engine.play(testing::make_sine_pcm(440.0, 1.0), retained(true));
        CONJURE_REQUIRE_OK(voice);
        testing::step_frames(engine, 2);
        const u64 cursor = engine.voice(voice.value())->cursorFrames;
        engine.set_paused(true);
        CHECK(engine.is_paused());
        backend.set_capture_frames(1600);
        testing::step_frames(engine, 3);
        CHECK(testing::peak_of(backend.captured()) == doctest::Approx(0.0));
        CHECK(engine.voice(voice.value())->cursorFrames == cursor + 240);
        CHECK(engine.is_playing(voice.value()));
        engine.set_paused(false);
        testing::step_frames(engine, 2);
        CHECK(engine.voice(voice.value())->cursorFrames > cursor + 240);
    }

    /*-----------------------------------------------------------------------*/
    // Limits and stealing

    TEST_CASE("audio_engine - 256 simultaneous voices all play and the 257th steals the lowest priority") {
        testing::log_capture logs = {};
        audio_engine engine(testing::null_settings());
        const std::shared_ptr<const pcm_buffer> clip = testing::make_sine_pcm(440.0, 2.0, 0.01f);
        std::vector<voice_id> voices = {};
        for (u32 index = 0; index < MAX_VOICES; ++index) {
            CAPTURE(index);
            play_params params = retained(true);
            params.retain = false;
            params.priority = index == 17 ? static_cast<u8>(10) : static_cast<u8>(128);
            const core::result<voice_id> voice = engine.play(clip, params);
            CONJURE_REQUIRE_OK(voice);
            voices.push_back(voice.value());
        }
        testing::step_frames(engine, 1);
        CHECK(engine.stats().activeVoices == MAX_VOICES);
        CHECK(engine.active_voice_count() == MAX_VOICES);
        for (u32 index = 0; index < MAX_VOICES; ++index) {
            CAPTURE(index);
            CHECK(testing::slot_stats(engine, index).state == voice_state::PLAYING);
        }

        const core::result<voice_id> extra = engine.play(clip, retained(true));
        CONJURE_REQUIRE_OK(extra);
        CHECK(engine.is_playing(extra.value()));
        CHECK(engine.voice(extra.value())->state == voice_state::PRIMING);
        CHECK_FALSE(engine.is_playing(voices[17]));   // the victim is fading out
        testing::step_frames(engine, 1);
        CHECK_FALSE(engine.is_valid(voices[17]));
        CHECK(engine.voice(extra.value())->state == voice_state::PLAYING);
        testing::step_frames(engine, 1);
        CHECK(testing::slot_stats(engine, 17).state == voice_state::PLAYING);
        CHECK(engine.stats().activeVoices == MAX_VOICES);
        CHECK(engine.stats().voicesDropped == 0);
        CHECK(engine.stats().peakVoices == MAX_VOICES + 1);
    }

    TEST_CASE("audio_engine - VOICE_LIMIT_REACHED when every voice is a high-priority retained loop") {
        testing::log_capture logs = {};
        audio_engine engine(testing::null_settings());
        const std::shared_ptr<const pcm_buffer> clip = testing::make_sine_pcm(440.0, 2.0, 0.01f);
        play_params params = retained(true);
        params.priority = 255;
        for (u32 index = 0; index < MAX_VOICES; ++index) {
            CAPTURE(index);
            CONJURE_REQUIRE_OK(engine.play(clip, params));
        }
        testing::step_frames(engine, 1);
        play_params low = params;
        low.priority = 1;
        CONJURE_CHECK_ERROR(engine.play(clip, low), audio_error::VOICE_LIMIT_REACHED);
        CONJURE_CHECK_ERROR(engine.play(clip, params), audio_error::VOICE_LIMIT_REACHED);
        CHECK(engine.stats().voicesDropped == 2);
        CHECK(engine.active_voice_count() == MAX_VOICES);
    }

    TEST_CASE("audio_engine - setters on a stale voice_id are no-ops") {
        testing::log_capture logs = {};
        audio_engine engine(testing::null_settings());
        const core::result<voice_id> voice = engine.play(testing::make_sine_pcm(440.0, 0.05), play_params{});
        CONJURE_REQUIRE_OK(voice);
        testing::step_until_ended(engine, voice.value(), 20);
        const voice_id stale = voice.value();
        CHECK_FALSE(engine.is_valid(stale));
        engine.set_volume(stale, 0.5f);
        engine.set_pitch(stale, 2.0f);
        engine.set_pan(stale, 1.0f);
        engine.set_loop(stale, true);
        engine.set_spatial(stale, true);
        engine.set_priority(stale, 1);
        engine.set_group(stale, MASTER_GROUP);
        engine.set_position(stale, math::vec3(1.0f));
        engine.set_attenuation(stale, attenuation_params{});
        engine.apply_params(stale, play_params{});
        engine.seek(stale, 1.0);
        engine.pause(stale);
        engine.resume(stale);
        engine.stop(stale);
        engine.release(stale);
        CHECK_FALSE(engine.voice(stale).has_value());
        CHECK_FALSE(engine.is_playing(stale));
        CHECK_FALSE(engine.is_valid(voice_id{}));
        voice_id garbage = {};
        garbage.key.index = 100000;
        garbage.key.generation = 5;
        CHECK_FALSE(engine.is_valid(garbage));
#if !CONJURE_DISTRIBUTION
        CHECK(logs.count(core::log_level::TRACE) >= 10);
#endif
        testing::step_frames(engine, 1);
    }

    TEST_CASE("audio_engine - non-finite setter arguments assert and are sanitised") {
        testing::log_capture logs = {};
        audio_engine engine(testing::null_settings());
        const core::result<voice_id> voice = engine.play(testing::make_sine_pcm(440.0, 1.0), retained(true));
        CONJURE_REQUIRE_OK(voice);
        const f32 nan = std::numeric_limits<f32>::quiet_NaN();
        CONJURE_CHECK_ASSERTS(engine.set_volume(voice.value(), nan));
        CONJURE_CHECK_ASSERTS(engine.set_pitch(voice.value(), nan));
        CONJURE_CHECK_ASSERTS(engine.set_pan(voice.value(), nan));
        CONJURE_CHECK_ASSERTS(engine.set_position(voice.value(), math::vec3(nan)));
        CONJURE_CHECK_ASSERTS(engine.set_group_gain(MASTER_GROUP, nan));
        testing::step_frames(engine, 2);
        CHECK(testing::slot_stats(engine, 0).gain == doctest::Approx(1.0));
        CHECK(testing::slot_stats(engine, 0).step == doctest::Approx(1.0));
        CHECK(engine.group(MASTER_GROUP)->gain == doctest::Approx(1.0));
    }

    TEST_CASE("audio_engine - mutators called off the main thread assert") {
        testing::log_capture logs = {};
        REQUIRE(core::jobs::is_main_thread());
        audio_engine engine(testing::null_settings());
        const core::result<voice_id> voice = engine.play(testing::make_sine_pcm(440.0, 1.0), retained(true));
        CONJURE_REQUIRE_OK(voice);
        testing::step_frames(engine, 1);
        const voice_id id = voice.value();

        std::function<void()> call = {};
        SUBCASE("set_volume") {
            call = [&engine, id]() {
                engine.set_volume(id, 0.5f);
            };
        }
        SUBCASE("stop") {
            call = [&engine, id]() {
                engine.stop(id);
            };
        }
        SUBCASE("set_group_gain") {
            call = [&engine]() {
                engine.set_group_gain(MASTER_GROUP, 0.5f);
            };
        }

        // A dedicated thread is never the main thread. The call still goes through (the assert
        // only reports), and the join orders it before everything the main thread does next.
        testing::expect_assert guard = {};
        {
            core::jobs::dedicated_thread caller("audio-off-main", [&call](std::stop_token) {
                call();
            });
            caller.join();
        }
#if CONJURE_ASSERTS_ENABLED
        CHECK(guard.count() == 1);
        CHECK(guard.last_message().find("main-thread only") != std::string::npos);
#endif
        testing::step_frames(engine, 1);
    }

    TEST_CASE("regression - code sweep F580 voice() read from a worker never returns a torn snapshot [parallel]") {
        testing::log_capture logs = {};
        audio_engine engine(testing::null_settings());
        const core::result<voice_id> voice = engine.play(testing::make_sine_pcm(440.0, 1.0), retained(true));
        CONJURE_REQUIRE_OK(voice);
        testing::step_frames(engine, 1);
        const voice_id id = voice.value();
        // set_volume publishes the volume and the effective gain it implies in one snapshot, so a snapshot
        // whose two fields disagree, or whose volume was never written, is a torn copy.
        constexpr std::array<f32, 4> VOLUMES = {0.125f, 0.25f, 0.5f, 0.75f};
        engine.set_volume(id, VOLUMES[0]);
        const std::optional<voice_info> first = engine.voice(id);
        REQUIRE(first.has_value());
        REQUIRE(first->volume == VOLUMES[0]);
        const f32 gainPerVolume = first->effectiveGain / first->volume;

        std::atomic<u32> reads = 0;
        std::atomic<u32> torn = 0;
        std::atomic<u32> readsAfterRelease = 0;
        std::atomic<bool> released = false;
        bool invalidAfterRelease = false;
        {
            core::jobs::dedicated_thread reader("f580-voice-reader", [&](std::stop_token stop) {
                while (!stop.stop_requested()) {
                    const bool releasedBefore = released.load(std::memory_order_acquire);
                    const std::optional<voice_info> info = engine.voice(id);
                    reads.fetch_add(1, std::memory_order_release);
                    if (!info.has_value()) {
                        continue;
                    }
                    if (releasedBefore) {
                        readsAfterRelease.fetch_add(1, std::memory_order_relaxed);
                    }
                    const bool written = std::find(VOLUMES.begin(), VOLUMES.end(), info->volume) != VOLUMES.end();
                    const bool consistent = std::abs(info->effectiveGain - info->volume * gainPerVolume) <= 1.0e-5f;
                    if (!written || !consistent) {
                        torn.fetch_add(1, std::memory_order_relaxed);
                    }
                }
            });
            while (reads.load(std::memory_order_acquire) == 0) {
                std::this_thread::yield();
            }
            for (u32 index = 0; index < 20000; ++index) {
                engine.set_volume(id, VOLUMES[index % VOLUMES.size()]);
                if (index % 16 == 0) {
                    testing::step_frames(engine, 1);
                }
            }
            // Released while the worker keeps reading: once the id is stale every read answers nullopt.
            engine.release(id);
            testing::step_frames(engine, 2);
            invalidAfterRelease = !engine.is_valid(id);
            released.store(true, std::memory_order_release);
            const u32 readsAtRelease = reads.load(std::memory_order_acquire);
            while (reads.load(std::memory_order_acquire) < readsAtRelease + 64) {
                std::this_thread::yield();
            }
            reader.request_stop();
            reader.join();
        }
        CHECK(invalidAfterRelease);
        CHECK(reads.load() > 64);
        CHECK(torn.load() == 0);
        CHECK(readsAfterRelease.load() == 0);
    }

    TEST_CASE("audio_engine - 10000 set_volume calls in one frame are all applied and spill") {
        testing::log_capture logs = {};
        audio_engine engine(testing::null_settings());
        const core::result<voice_id> voice = engine.play(testing::make_sine_pcm(440.0, 1.0), retained(true));
        CONJURE_REQUIRE_OK(voice);
        for (u32 index = 0; index < 10000; ++index) {
            engine.set_volume(voice.value(), static_cast<f32>(index % 7) * 0.1f);
        }
        engine.set_volume(voice.value(), 0.3f);
        CHECK(engine.stats().commandsSpilled > 0);
        CHECK(engine.stats().commandsSent >= 10001);
        testing::step_frames(engine, 3);
        CHECK(testing::slot_stats(engine, 0).gain == doctest::Approx(0.3));
        CHECK(engine.stats().commandsSpilled < engine.stats().commandsSent);
    }

    /*-----------------------------------------------------------------------*/
    // Streaming

    TEST_CASE("regression - #368 live engine refills after play without updates" * doctest::timeout(30)) {
        live_stream_player player{};
        const voice_id voice = player.start(streamed_clip(3.0));
        player.advance_without_updates(voice);
    }

    TEST_CASE("regression - #368 live engine refills after a streamed seek" * doctest::timeout(30)) {
        live_stream_player player{};
        const voice_id voice = player.start(streamed_clip(3.0));
        player.output().pull();
        REQUIRE(player.info(voice).cursorFrames == MIX_BLOCK_FRAMES);
        player.engine.seek(voice, 1.0);
        player.output().pull();   // acknowledge the pause
        const auto landed = [&]() {
            testing::step_frames(player.engine, 1);
            return player.info(voice).cursorFrames == 48000;
        };
        const bool resumed = testing::spin_until_polls(landed, LIVE_PROGRESS_POLLS);
        const u64 seekCursor = player.info(voice).cursorFrames;
        CAPTURE(seekCursor);
        REQUIRE(resumed);
        REQUIRE(player.info(voice).state == voice_state::PLAYING);
        player.output().pull();
        REQUIRE(player.info(voice).cursorFrames == 48000 + MIX_BLOCK_FRAMES);
        player.advance_without_updates(voice);
    }

    TEST_CASE("regression - #368 live engine refills a reused stream slot" * doctest::timeout(30)) {
        live_stream_player player{};
        const audio_clip first = streamed_clip(3.0);
        const voice_id ended = player.start(first);
        // Leave only the stopped stream's slot available for the new stereo decoder.
        play_params paused = {};
        paused.startPaused = true;
        for (u32 index = 1; index < MAX_STREAMING_VOICES; ++index) {
            CONJURE_REQUIRE_OK(player.engine.play(first, paused));
        }
        REQUIRE(player.engine.stats().streamingVoices == MAX_STREAMING_VOICES);
        player.output().pull();
        REQUIRE(player.info(ended).cursorFrames == MIX_BLOCK_FRAMES);
        player.engine.stop(ended, 0.0f);
        player.output().pull();
        const u64 stoppedAt = player.info(ended).cursorFrames;
        const auto released = [&]() {
            testing::step_frames(player.engine, 1);
            return player.engine.stats().streamingVoices < MAX_STREAMING_VOICES;
        };
        const bool retired = testing::spin_until_polls(released, LIVE_PROGRESS_POLLS);
        CAPTURE(stoppedAt);
        CAPTURE(player.engine.stats().streamingVoices);
        REQUIRE(retired);
        REQUIRE_FALSE(player.engine.is_valid(ended));
        REQUIRE(player.engine.stats().streamingVoices == MAX_STREAMING_VOICES - 1);
        const voice_id replacement = player.start(streamed_clip(3.0, 2));
        REQUIRE(replacement != ended);
        REQUIRE(player.engine.stats().streamingVoices == MAX_STREAMING_VOICES);
        player.advance_without_updates(replacement);
    }

    TEST_CASE("regression - #368 live engine takes a stream over from the stand-in" * doctest::timeout(30)) {
        testing::log_capture logs = {};
        live_stream_player player(true);
        REQUIRE(player.engine.backend_kind() == audio_backend_kind::NULL_BACKEND);
        REQUIRE(player.engine.stats().fellBackToNull);
        const voice_id voice = player.start(streamed_clip(3.0));
        const u64 before = player.info(voice).cursorFrames;
        REQUIRE(before > 0);
        const u64 sent = player.engine.stats().commandsSent;
        player.engine.update(5.0f);   // trigger the automatic search, with the restart job inline
        player.engine.end_frame();
        REQUIRE_FALSE(player.engine.stats().fellBackToNull);
        REQUIRE(player.engine.last_backend_error() == nullptr);
        REQUIRE(player.engine.stats().commandsSent == sent);
        REQUIRE(player.info(voice).cursorFrames == before);
        player.output().pull();
        REQUIRE(player.info(voice).cursorFrames == before + MIX_BLOCK_FRAMES);
        player.advance_without_updates(voice);
    }

    TEST_CASE("audio_engine - a streamed clip with jobs == nullptr matches the PCM render sample for sample") {
        testing::log_capture logs = {};
        const audio_clip streamed = streamed_clip(0.3);
        const audio_clip pcm = pcm_clip_of(streamed);
        REQUIRE(streamed.is_streamed());
        REQUIRE(pcm.info.frameCount == streamed.info.frameCount);

        audio_engine streamEngine(testing::null_settings());
        const core::result<voice_id> streamVoice = streamEngine.play(streamed, retained());
        CONJURE_REQUIRE_OK(streamVoice);
        CHECK(streamVoice.value().is_valid());
        CHECK(streamEngine.voice(streamVoice.value())->streamed);
        CHECK(streamEngine.stats().streamingVoices == 1);
        const std::vector<f32> streamedRender = render_whole(streamEngine, streamVoice.value(), 60);
        CHECK_FALSE(streamEngine.is_playing(streamVoice.value()));
        CHECK(streamEngine.voice(streamVoice.value())->state == voice_state::FINISHED);
        CHECK(streamEngine.stats().underruns == 0);
        streamEngine.release(streamVoice.value());
        streamEngine.end_frame();
        CHECK(streamEngine.stats().streamingVoices == 0);

        audio_engine pcmEngine(testing::null_settings());
        const core::result<voice_id> pcmVoice = pcmEngine.play(pcm, retained());
        CONJURE_REQUIRE_OK(pcmVoice);
        const std::vector<f32> pcmRender = render_whole(pcmEngine, pcmVoice.value(), 60);

        REQUIRE(streamedRender.size() == pcmRender.size());
        CHECK(testing::peak_of(pcmRender) > 0.3f);
        usize mismatches = 0;
        for (usize index = 0; index < pcmRender.size(); ++index) {
            if (streamedRender[index] != pcmRender[index]) {
                ++mismatches;
            }
        }
        CHECK(mismatches == 0);
    }

    TEST_CASE("audio_engine - a streamed clip completes with a 2-worker job system") {
        testing::log_capture logs = {};
        core::jobs::job_system jobs = {};
        core::jobs::job_system_desc desc = {};
        desc.workerCount = 2;
        CONJURE_REQUIRE_OK(jobs.start(desc));
        {
            audio_settings settings = testing::null_settings();
            settings.jobs = &jobs;
            audio_engine engine(settings);
            const audio_clip clip = streamed_clip(0.5, 2);
            const core::result<voice_id> voice = engine.play(clip, retained());
            CONJURE_REQUIRE_OK(voice);
            CHECK(engine.is_playing(voice.value()));
            const u32 frames = testing::step_until_ended_paced(engine, voice.value(), STREAMING_TIMEOUT, [] {});
            CHECK(frames >= 30);
            CHECK(engine.voice(voice.value())->state == voice_state::FINISHED);
            CHECK(engine.voice(voice.value())->cursorFrames == 24000);
        }
        jobs.stop();
    }

    TEST_CASE("audio_engine - streamed voices loop, seek and stream slots are limited to 32") {
        testing::log_capture logs = {};
        audio_engine engine(testing::null_settings());
        const audio_clip clip = streamed_clip(0.1);
        const core::result<voice_id> looping = engine.play(clip, retained(true));
        CONJURE_REQUIRE_OK(looping);
        testing::step_frames(engine, 20);
        CHECK(engine.is_playing(looping.value()));
        CHECK(engine.stats().loops >= 2);
        CHECK(engine.voice(looping.value())->cursorFrames < 4800);

        engine.seek(looping.value(), 0.05);
        testing::step_frames(engine, 3);
        CHECK(engine.is_playing(looping.value()));
        CHECK(engine.voice(looping.value())->state == voice_state::PLAYING);
        engine.release(looping.value());
        testing::step_frames(engine, 2);

        std::vector<voice_id> voices = {};
        for (u32 index = 0; index < MAX_STREAMING_VOICES; ++index) {
            CAPTURE(index);
            const core::result<voice_id> voice = engine.play(clip, retained(true));
            CONJURE_REQUIRE_OK(voice);
            voices.push_back(voice.value());
        }
        CHECK(engine.stats().streamingVoices == MAX_STREAMING_VOICES);
        CONJURE_CHECK_ERROR(engine.play(clip, retained(true)), audio_error::STREAM_SLOT_LIMIT);
        CHECK(engine.stats().voicesDropped == 1);
        testing::step_frames(engine, 3);
        CHECK(engine.active_voice_count() == MAX_STREAMING_VOICES);
        engine.release(voices[0]);
        testing::step_frames(engine, 2);
        CONJURE_REQUIRE_OK(engine.play(clip, retained(true)));
    }

    /*-----------------------------------------------------------------------*/
    // Lifetime

    TEST_CASE("audio_engine - a voice keeps playing the old pcm_buffer after the clip is republished") {
        testing::log_capture logs = {};
        audio_engine engine(testing::null_settings());
        std::shared_ptr<const pcm_buffer> original = testing::make_sine_pcm(440.0, 1.0);
        audio_clip clip = make_pcm_clip(original);
        const core::result<voice_id> voice = engine.play(clip, retained(true), 1);
        CONJURE_REQUIRE_OK(voice);
        CHECK(original.use_count() == 3);   // local, clip, voice

        clip = make_pcm_clip(testing::make_sine_pcm(880.0, 0.5));   // "hot reload" publishes a new buffer
        CHECK(original.use_count() == 2);
        testing::step_frames(engine, 3);
        CHECK(engine.is_playing(voice.value()));
        CHECK(engine.voice(voice.value())->clipVersion == 1);
        CHECK(engine.voice(voice.value())->clipFrames == 48000);

        engine.release(voice.value());
        testing::step_frames(engine, 2);
        CHECK(original.use_count() == 1);
    }

    TEST_CASE("audio_engine - destruction with 100 live voices releases everything") {
        testing::memory_guard guard = {};
        {
            // The capture lives inside the guarded scope: its stored messages are allocations too.
            testing::log_capture logs = {};
            audio_engine engine(testing::null_settings());
            const std::shared_ptr<const pcm_buffer> clip = testing::make_sine_pcm(440.0, 1.0, 0.1f, 2);
            const audio_clip streamed = streamed_clip(0.5);
            for (u32 index = 0; index < 90; ++index) {
                CAPTURE(index);
                CONJURE_REQUIRE_OK(engine.play(clip, retained(index % 2 == 0)));
            }
            for (u32 index = 0; index < 10; ++index) {
                CAPTURE(index);
                CONJURE_REQUIRE_OK(engine.play(streamed, retained(true)));
            }
            testing::step_frames(engine, 3);
            CHECK(engine.active_voice_count() == 100);
            CHECK(logs.count(core::log_level::ERR) == 0);
        }
        guard.check();
    }

    TEST_CASE("audio_engine - destruction logs the live retained voices") {
        testing::log_capture logs = {};
        {
            audio_engine engine(testing::null_settings());
            CONJURE_REQUIRE_OK(engine.play(testing::make_sine_pcm(440.0, 1.0), retained(true)));
            CONJURE_REQUIRE_OK(engine.play(testing::make_sine_pcm(440.0, 1.0), retained(true)));
            testing::step_frames(engine, 1);
        }
        CHECK(logs.contains(core::log_level::INFO, "2 live retained voice"));
    }

    TEST_CASE("audio_engine - update and end_frame tolerate zero and negative deltas") {
        testing::log_capture logs = {};
        audio_engine engine(testing::null_settings());
        const core::result<voice_id> voice = engine.play(testing::make_sine_pcm(440.0, 1.0), retained());
        CONJURE_REQUIRE_OK(voice);
        engine.update(0.0f);
        engine.update(-1.0f);
        engine.update(std::numeric_limits<f32>::quiet_NaN());
        engine.end_frame();
        CHECK(engine.voice(voice.value())->cursorFrames == 0);
        CHECK(engine.stats().framesRendered == 0);
        CHECK(engine.is_playing(voice.value()));
    }

    /*-----------------------------------------------------------------------*/
    // Groups through the voice API

    TEST_CASE("audio_engine - play with a stale or unknown group fails with INVALID_GROUP") {
        testing::log_capture logs = {};
        audio_engine engine(testing::null_settings());
        group_id stale = {};
        stale.index = 5;
        stale.generation = 3;
        play_params params = retained();
        params.group = stale;
        CONJURE_CHECK_ERROR(engine.play(testing::make_sine_pcm(440.0, 1.0), params), audio_error::INVALID_GROUP);

        group_desc desc = {};
        desc.name = core::string_id("Removed");
        const core::result<group_id> removed = engine.create_group(desc);
        CONJURE_REQUIRE_OK(removed);
        CONJURE_REQUIRE_OK(engine.remove_group(removed.value()));
        params.group = removed.value();
        CONJURE_CHECK_ERROR(engine.play(testing::make_sine_pcm(440.0, 1.0), params), audio_error::INVALID_GROUP);
        // The group is checked before a stream slot is taken.
        CONJURE_CHECK_ERROR(engine.play(streamed_clip(0.1), params), audio_error::INVALID_GROUP);
        CHECK(engine.stats().streamingVoices == 0);
        CHECK(engine.active_voice_count() == 0);
#if !CONJURE_DISTRIBUTION
        CHECK(logs.contains(core::log_level::TRACE, "invalid or stale group"));
#endif

        params.group = MASTER_GROUP;
        CONJURE_REQUIRE_OK(engine.play(testing::make_sine_pcm(440.0, 1.0), params));
    }

    TEST_CASE("audio_engine - set_group and apply_params move a voice to a live group") {
        testing::log_capture logs = {};
        audio_engine engine(testing::null_settings());
        group_desc musicDesc = {};
        musicDesc.name = core::string_id("Music");
        musicDesc.gain = 0.5f;
        group_desc sfxDesc = {};
        sfxDesc.name = core::string_id("Sfx");
        sfxDesc.gain = 0.25f;
        const core::result<group_id> music = engine.create_group(musicDesc);
        const core::result<group_id> sfx = engine.create_group(sfxDesc);
        CONJURE_REQUIRE_OK(music);
        CONJURE_REQUIRE_OK(sfx);

        const core::result<voice_id> voice = engine.play(testing::make_sine_pcm(440.0, 1.0), retained(true));
        CONJURE_REQUIRE_OK(voice);
        testing::step_frames(engine, 1);
        CHECK(testing::slot_stats(engine, 0).groupIndex == MASTER_GROUP.index);
        CHECK(engine.voice(voice.value())->effectiveGain == doctest::Approx(1.0));

        engine.set_group(voice.value(), music.value());
        CHECK(engine.voice(voice.value())->group == music.value());
        CHECK(engine.voice(voice.value())->effectiveGain == doctest::Approx(0.5));
        testing::step_frames(engine, 1);
        CHECK(testing::slot_stats(engine, 0).groupIndex == music.value().index);

        play_params moved = retained(true);
        moved.group = sfx.value();
        engine.apply_params(voice.value(), moved);
        testing::step_frames(engine, 1);
        CHECK(engine.voice(voice.value())->group == sfx.value());
        CHECK(engine.voice(voice.value())->effectiveGain == doctest::Approx(0.25));
        CHECK(testing::slot_stats(engine, 0).groupIndex == sfx.value().index);

        // apply_params with a stale group keeps the current one.
        moved.group.index = 9;
        moved.group.generation = 9;
        engine.apply_params(voice.value(), moved);
        testing::step_frames(engine, 1);
        CHECK(engine.voice(voice.value())->group == sfx.value());
        CHECK(testing::slot_stats(engine, 0).groupIndex == sfx.value().index);
    }

    /*-----------------------------------------------------------------------*/
    // Regressions from the module review

    TEST_CASE("regression - audio review 1 device loss keeps retrying after a failed restart and recovers") {
        testing::log_capture logs = {};
        audio_settings settings = testing::null_settings();
        settings.recoveryBackoffSeconds = 2.0f * testing::FRAME_SECONDS;
        settings.maxRecoveryAttempts = 5;
        audio_engine engine(settings);
        null_backend &backend = *engine.null_backend_instance();
        const core::result<voice_id> voice = engine.play(testing::make_sine_pcm(440.0, 1.0), retained(true));
        CONJURE_REQUIRE_OK(voice);
        testing::step_frames(engine, 2);
        const u64 frozenCursor = engine.voice(voice.value())->cursorFrames;
        CHECK(frozenCursor == 1600);

        // The first two restarts fail, which leaves the backend STOPPED rather than LOST: the
        // engine must keep retrying from its own state (A14), not from the backend's.
        backend.fail_next_starts(2);
        backend.simulate_device_loss();
        testing::step_frames(engine, 1);
        CHECK(engine.stats().deviceState == device_state::LOST);
        CHECK(engine.is_playing(voice.value()));
        CHECK(engine.voice(voice.value())->cursorFrames == frozenCursor);
        CHECK(logs.count(core::log_level::WARN) == 0);   // the device may still come back by itself (#414)

        u32 frames = 1;
        while (engine.stats().deviceRestarts == 0 && frames < 20) {
            testing::step_frames(engine, 1);
            ++frames;
            if (engine.stats().deviceRestarts == 0) {
                CHECK(engine.stats().deviceState == device_state::LOST);
                CHECK(engine.voice(voice.value())->cursorFrames == frozenCursor);   // frozen while down
            }
        }
        CHECK(frames == 6);   // attempts after 2, 4 and 6 frames of backoff; the third succeeds
        CHECK(engine.stats().deviceRestarts == 1);
        CHECK_FALSE(engine.stats().fellBackToNull);
        CHECK(engine.backend_kind() == audio_backend_kind::NULL_BACKEND);
        CHECK(engine.null_backend_instance() == &backend);
        CHECK(engine.stats().deviceState == device_state::RUNNING);
        CHECK(logs.contains(core::log_level::WARN, "audio device lost"));
        CHECK(logs.contains(core::log_level::INFO, "recovered after 3 attempt"));

        testing::step_frames(engine, 2);
        CHECK(engine.voice(voice.value())->cursorFrames > frozenCursor);
        CHECK(engine.is_playing(voice.value()));
    }

    TEST_CASE("regression - #118 a device that returns by itself before the first retry is not restarted") {
        testing::log_capture logs = {};
        audio_settings settings = testing::null_settings();
        settings.recoveryBackoffSeconds = 2.0f * testing::FRAME_SECONDS;
        audio_engine engine(settings);
        null_backend &backend = *engine.null_backend_instance();
        const core::result<voice_id> voice = engine.play(testing::make_sine_pcm(440.0, 1.0), retained(true));
        CONJURE_REQUIRE_OK(voice);
        testing::step_frames(engine, 2);
        const u64 frozenCursor = engine.voice(voice.value())->cursorFrames;
        CHECK(frozenCursor == 1600);

        // What miniaudio does when the default output changes: it stops the device, moves it and starts it
        // again, and its notifications read LOST and then RUNNING.
        backend.simulate_device_loss();
        testing::step_frames(engine, 1);
        CHECK(engine.stats().deviceState == device_state::LOST);
        CHECK(engine.voice(voice.value())->cursorFrames == frozenCursor);
        backend.simulate_device_return();
        testing::step_frames(engine, 1);
        CHECK(engine.stats().deviceState == device_state::RUNNING);
        CHECK(engine.voice(voice.value())->cursorFrames == frozenCursor + testing::FRAME_FRAMES);
        CHECK(logs.contains(core::log_level::INFO, "audio output changed or came back; sound goes on"));
        CHECK(logs.count(core::log_level::WARN) == 0);

        // Long past the backoff nothing has reopened the device, and the voice played on.
        testing::step_frames(engine, 10);
        CHECK(engine.stats().deviceRestarts == 0);
        CHECK(engine.stats().deviceState == device_state::RUNNING);
        CHECK(engine.voice(voice.value())->cursorFrames == frozenCursor + 11 * testing::FRAME_FRAMES);
        CHECK_FALSE(logs.contains(core::log_level::INFO, "recovered after"));
        CHECK_FALSE(engine.stats().fellBackToNull);
    }

    TEST_CASE("regression - #118 the backoff of a device restart counts from the loss that is still there") {
        testing::log_capture logs = {};
        audio_settings settings = testing::null_settings();
        settings.recoveryBackoffSeconds = 2.0f * testing::FRAME_SECONDS;
        audio_engine engine(settings);
        null_backend &backend = *engine.null_backend_instance();

        // A first loss ends by itself after one frame; the second one stays.
        backend.simulate_device_loss();
        testing::step_frames(engine, 1);
        backend.simulate_device_return();
        testing::step_frames(engine, 1);
        REQUIRE(engine.stats().deviceState == device_state::RUNNING);
        backend.simulate_device_loss();
        testing::step_frames(engine, 1);
        CHECK(engine.stats().deviceState == device_state::LOST);
        CHECK(engine.stats().deviceRestarts == 0);   // one frame into the second loss, not three into the first
        testing::step_frames(engine, 1);
        CHECK(engine.stats().deviceRestarts == 1);
        CHECK(engine.stats().deviceState == device_state::RUNNING);
        CHECK(logs.contains(core::log_level::INFO, "recovered after 1 attempt"));
    }

    TEST_CASE("regression - #118 a device move that ends without a start stays lost and is reopened") {
        // WASAPI reports the move before it starts the device again, and reports nothing more when that start
        // fails. Taking the move for a running device ended the recovery, and the game stayed silent for good.
        testing::log_capture logs = {};
        audio_settings settings = testing::null_settings();
        settings.recoveryBackoffSeconds = 3.0f * testing::FRAME_SECONDS;
        audio_engine engine(settings);
        null_backend &backend = *engine.null_backend_instance();
        const core::result<voice_id> voice = engine.play(testing::make_sine_pcm(440.0, 1.0), retained(true));
        CONJURE_REQUIRE_OK(voice);
        testing::step_frames(engine, 2);
        const u64 frozenCursor = engine.voice(voice.value())->cursorFrames;

        backend.simulate_device_loss();
        testing::step_frames(engine, 1);
        backend.simulate_failed_device_move();   // once more, as the OS reports the change once per device role
        CHECK(backend.state() == device_state::LOST);
        testing::step_frames(engine, 1);
        CHECK(engine.stats().deviceState == device_state::LOST);
        CHECK(engine.stats().deviceRestarts == 0);
        CHECK(engine.voice(voice.value())->cursorFrames == frozenCursor);
        CHECK_FALSE(logs.contains(core::log_level::INFO, "sound goes on"));

        testing::step_frames(engine, 1);   // the backoff has passed
        CHECK(engine.stats().deviceRestarts == 1);
        CHECK(engine.stats().deviceState == device_state::RUNNING);
        CHECK(logs.contains(core::log_level::INFO, "recovered after 1 attempt"));
        testing::step_frames(engine, 1);
        CHECK(engine.voice(voice.value())->cursorFrames > frozenCursor);
    }

    TEST_CASE("regression - #118 the main thread does not reopen the device while it waits for another job") {
        // The frame waits for its own jobs after update() and helps with queued ones meanwhile. Picking up the
        // restart there would stall the frame after all.
        testing::log_capture logs = {};
        core::jobs::job_system jobs = {};
        core::jobs::job_system_desc desc = {};
        desc.workerCount = 1;
        CONJURE_REQUIRE_OK(jobs.start(desc));
        {
            audio_settings settings = testing::null_settings();
            settings.jobs = &jobs;
            settings.recoveryBackoffSeconds = 2.0f * testing::FRAME_SECONDS;
            audio_engine engine(settings);
            null_backend &backend = *engine.null_backend_instance();
            held_worker worker(jobs);
            backend.simulate_device_loss();
            testing::step_frames(engine, 3);
            REQUIRE(jobs.stats().queuedNow == 1);

            bool stageRan = false;
            const core::jobs::job_handle stage = jobs.schedule([&stageRan]() {
                stageRan = true;
            });
            jobs.wait(stage);   // the only worker is held, so this thread runs the job
            CHECK(stageRan);
            CHECK(backend.state() == device_state::LOST);
            CHECK(jobs.stats().queuedNow == 1);

            worker.release();
            jobs.wait_idle();
            testing::step_frames(engine, 1);
            CHECK(engine.stats().deviceRestarts == 1);
            CHECK(engine.stats().deviceState == device_state::RUNNING);
        }
        jobs.stop();
    }

    TEST_CASE("regression - #118 a lost device is reopened by a job, and update does not wait for it") {
        // Reopening a device takes the operating system from tens of milliseconds to seconds. update() did it
        // itself, once per backoff, and the frame stood still for that long.
        testing::log_capture logs = {};
        core::jobs::job_system jobs = {};
        core::jobs::job_system_desc desc = {};
        desc.workerCount = 1;
        CONJURE_REQUIRE_OK(jobs.start(desc));
        {
            audio_settings settings = testing::null_settings();
            settings.jobs = &jobs;
            settings.recoveryBackoffSeconds = 2.0f * testing::FRAME_SECONDS;
            audio_engine engine(settings);
            null_backend &backend = *engine.null_backend_instance();
            const core::result<voice_id> voice = engine.play(testing::make_sine_pcm(440.0, 1.0), retained(true));
            CONJURE_REQUIRE_OK(voice);
            testing::step_frames(engine, 2);
            const u64 frozenCursor = engine.voice(voice.value())->cursorFrames;

            // The only worker is busy, so the restart stays queued for as long as the case needs.
            held_worker worker(jobs);
            backend.simulate_device_loss();
            testing::step_frames(engine, 3);   // the loss is seen, and the backoff of two frames has passed
            CHECK(jobs.stats().queuedNow == 1);
            CHECK(backend.state() == device_state::LOST);   // update() has not touched the device
            CHECK(engine.stats().deviceRestarts == 0);
            CHECK(engine.stats().deviceState == device_state::LOST);

            // The frames go on meanwhile, with the voice frozen as during any loss.
            testing::step_frames(engine, 5);
            CHECK(jobs.stats().queuedNow == 1);
            CHECK(engine.is_playing(voice.value()));
            CHECK(engine.voice(voice.value())->cursorFrames == frozenCursor);
            CHECK(engine.stats().deviceState == device_state::LOST);

            worker.release();
            jobs.wait_idle();
            CHECK(backend.state() == device_state::RUNNING);   // the job reopened the device
            CHECK(engine.stats().deviceRestarts == 0);         // and the next update takes its result
            testing::step_frames(engine, 1);
            CHECK(engine.stats().deviceRestarts == 1);
            CHECK(engine.stats().deviceState == device_state::RUNNING);
            CHECK(logs.contains(core::log_level::INFO, "recovered after 1 attempt"));
            CHECK_FALSE(engine.stats().fellBackToNull);
            testing::step_frames(engine, 2);
            CHECK(engine.voice(voice.value())->cursorFrames > frozenCursor);
        }
        jobs.stop();
    }

    TEST_CASE("regression - #118 a loss reported while a restart is under way starts no second restart") {
        testing::log_capture logs = {};
        core::jobs::job_system jobs = {};
        core::jobs::job_system_desc desc = {};
        desc.workerCount = 1;
        CONJURE_REQUIRE_OK(jobs.start(desc));
        {
            audio_settings settings = testing::null_settings();
            settings.jobs = &jobs;
            settings.recoveryBackoffSeconds = 2.0f * testing::FRAME_SECONDS;
            audio_engine engine(settings);
            null_backend &backend = *engine.null_backend_instance();

            held_worker worker(jobs);
            backend.simulate_device_loss();
            testing::step_frames(engine, 3);
            REQUIRE(jobs.stats().queuedNow == 1);
            const u64 scheduled = jobs.stats().scheduled;

            SUBCASE("before the job has reopened the device") {
                // Five more backoffs pass and the device reports its loss again: the one restart stays the only one.
                backend.simulate_device_loss();
                testing::step_frames(engine, 10);
                CHECK(jobs.stats().scheduled == scheduled);
                CHECK(jobs.stats().queuedNow == 1);
                worker.release();
                jobs.wait_idle();
                testing::step_frames(engine, 1);
                CHECK(engine.stats().deviceRestarts == 1);
                CHECK(engine.stats().deviceState == device_state::RUNNING);
                testing::step_frames(engine, 10);
                CHECK(jobs.stats().scheduled == scheduled);
                CHECK(engine.stats().deviceRestarts == 1);
            }

            SUBCASE("after the job has reopened it and before the engine took the result") {
                // That is a new loss of the reopened device: the first restart counts, and a second one follows
                // after a backoff of its own.
                worker.release();
                jobs.wait_idle();
                REQUIRE(backend.state() == device_state::RUNNING);
                backend.simulate_device_loss();
                testing::step_frames(engine, 1);
                CHECK(engine.stats().deviceRestarts == 1);
                CHECK(engine.stats().deviceState == device_state::LOST);
                CHECK(jobs.stats().scheduled == scheduled);
                testing::step_frames(engine, 2);
                jobs.wait_idle();
                testing::step_frames(engine, 1);
                CHECK(jobs.stats().scheduled == scheduled + 1);
                CHECK(engine.stats().deviceRestarts == 2);
                CHECK(engine.stats().deviceState == device_state::RUNNING);
            }
            CHECK_FALSE(engine.stats().fellBackToNull);
        }
        jobs.stop();
    }

    TEST_CASE("regression - #118 a restart that is still queued ends with the engine") {
        testing::log_capture logs = {};
        core::jobs::job_system jobs = {};
        core::jobs::job_system_desc desc = {};
        desc.workerCount = 1;
        CONJURE_REQUIRE_OK(jobs.start(desc));
        {
            // The worker stays held until after the engine has gone, so nothing but the engine can run the job.
            std::atomic<u32> starts = 0;
            held_worker worker(jobs);
            {
                audio_settings settings = testing::null_settings();
                settings.jobs = &jobs;
                settings.recoveryBackoffSeconds = 2.0f * testing::FRAME_SECONDS;
                audio_engine engine(settings);
                engine.null_backend_instance()->count_starts_in(starts);
                engine.null_backend_instance()->simulate_device_loss();
                testing::step_frames(engine, 3);
                REQUIRE(jobs.stats().queuedNow == 1);
            }
            CHECK(jobs.stats().queuedNow == 0);   // a job left behind would use the engine after it is gone
            CHECK(starts.load() == 0);            // and closing the engine opens no device
        }
        jobs.stop();
    }

    TEST_CASE("regression - #118 enumerate_devices lets a queued restart finish, select_device cancels it") {
        testing::log_capture logs = {};
        core::jobs::job_system jobs = {};
        core::jobs::job_system_desc desc = {};
        desc.workerCount = 1;
        CONJURE_REQUIRE_OK(jobs.start(desc));
        {
            held_worker worker(jobs);
            audio_settings settings = testing::null_settings();
            settings.jobs = &jobs;
            settings.recoveryBackoffSeconds = 2.0f * testing::FRAME_SECONDS;
            audio_engine engine(settings);
            null_backend &backend = *engine.null_backend_instance();
            backend.simulate_device_loss();
            testing::step_frames(engine, 3);
            REQUIRE(jobs.stats().queuedNow == 1);

            SUBCASE("enumerate_devices") {
                const core::result<std::vector<audio_device_info>> devices = engine.enumerate_devices();
                CONJURE_REQUIRE_OK(devices);
                CHECK(devices.value().size() == 1);
                CHECK(jobs.stats().queuedNow == 0);
                CHECK(backend.state() == device_state::RUNNING);
                testing::step_frames(engine, 1);
                CHECK(engine.stats().deviceRestarts == 1);
            }

            SUBCASE("select_device") {
                CONJURE_REQUIRE_OK(engine.select_device("Null Output"));
                CHECK(jobs.stats().queuedNow == 0);
                CHECK(backend.state() == device_state::RUNNING);
                // The selection's own start; the cancelled restart opened none.
                CHECK(engine.stats().deviceRestarts == 1);
                testing::step_frames(engine, 4);
                CHECK(engine.stats().deviceRestarts == 1);
                CHECK(engine.stats().deviceState == device_state::RUNNING);
            }
            CHECK_FALSE(engine.stats().fellBackToNull);
        }
        jobs.stop();
    }

    TEST_CASE("regression - audio review 1 device loss falls back to the null backend after maxRecoveryAttempts") {
        testing::log_capture logs = {};
        audio_settings settings = testing::null_settings();
        settings.recoveryBackoffSeconds = 0.0f;
        settings.maxRecoveryAttempts = 3;
        audio_engine engine(settings);
        null_backend &backend = *engine.null_backend_instance();
        const core::result<voice_id> voice = engine.play(testing::make_sine_pcm(440.0, 0.2), retained());
        CONJURE_REQUIRE_OK(voice);
        testing::step_frames(engine, 2);

        backend.fail_next_starts(100);
        backend.simulate_device_loss();
        testing::step_frames(engine, 1);   // attempt 1
        CHECK(engine.stats().deviceState == device_state::LOST);
        CHECK_FALSE(engine.stats().fellBackToNull);
        testing::step_frames(engine, 1);   // attempt 2
        CHECK_FALSE(engine.stats().fellBackToNull);
        CHECK(engine.is_playing(voice.value()));
        testing::step_frames(engine, 1);   // attempt 3: give up, swap in a fresh null backend
        CHECK(engine.stats().fellBackToNull);
        CHECK(engine.backend_kind() == audio_backend_kind::NULL_BACKEND);
        REQUIRE(engine.null_backend_instance() != nullptr);
        CHECK(engine.stats().deviceState == device_state::RUNNING);
        REQUIRE(engine.last_backend_error() != nullptr);
        CHECK(engine.last_backend_error()->is(audio_error::DEVICE_START_FAILED));
        CHECK(logs.contains(core::log_level::WARN, "falling back to the null backend"));

        // The frozen voice finishes on the null backend instead of hanging whoever waits for it.
        const u32 frames = testing::step_until_ended(engine, voice.value(), 30);
        CHECK(frames < 30);
        CHECK_FALSE(engine.is_playing(voice.value()));
        CHECK(engine.voice(voice.value())->state == voice_state::FINISHED);
        CHECK(engine.stats().deviceRestarts == 0);
    }

    /*-----------------------------------------------------------------------*/
    // Regressions: a changed or missing output (#414)

    TEST_CASE("regression - #414 an output that changes is one INFO and no warning") {
        // Windows stops and starts the device more than once while it changes the default output. Each time was a
        // WARN about a lost device, though the sound had gone on by the next frame.
        testing::log_capture logs = {};
        audio_settings settings = testing::null_settings();
        settings.recoveryBackoffSeconds = 10.0f * testing::FRAME_SECONDS;
        audio_engine engine(settings);
        null_backend &device = *engine.null_backend_instance();
        const auto change_output = [&engine, &device] {
            device.simulate_device_loss();
            testing::step_frames(engine, 1);
            device.simulate_device_return();
            testing::step_frames(engine, 1);
            REQUIRE(engine.stats().deviceState == device_state::RUNNING);
        };
        const auto change_lines = [&logs] {
            const std::vector<std::string> lines = logs.messages(core::log_level::INFO);
            return std::count_if(lines.begin(), lines.end(), [](const std::string &line) {
                return line.find("audio output changed or came back; sound goes on") != std::string::npos;
            });
        };

        change_output();
        change_output();
        CHECK(change_lines() == 1);

        SUBCASE("a change after the backoff has a line of its own") {
            testing::step_frames(engine, 12);
            change_output();
            CHECK(change_lines() == 2);
            CHECK(logs.count(core::log_level::WARN) == 0);
        }
        SUBCASE("a device that keeps stopping writes about one line per backoff") {
            // 60 frames are six backoffs. Counted from the last return instead of the last line, the quiet time
            // would never end, and the log would not show that anything is wrong.
            for (u32 change = 0; change < 30; ++change) {
                change_output();
            }
            CHECK(change_lines() >= 5);
            CHECK(change_lines() <= 7);
            CHECK(logs.count(core::log_level::WARN) == 0);
        }
        SUBCASE("a loss that stays is a warning after the change") {
            device.simulate_device_loss();
            testing::step_frames(engine, 14);
            CHECK(engine.stats().deviceRestarts == 1);
            CHECK(change_lines() == 1);
            CHECK(logs.count(core::log_level::WARN) == 1);
        }
    }

    TEST_CASE("regression - #414 a lost device is a warning once, when the first restart is due") {
        testing::log_capture logs = {};
        audio_settings settings = testing::null_settings();
        settings.recoveryBackoffSeconds = 2.0f * testing::FRAME_SECONDS;
        audio_engine engine(settings);
        null_backend &device = *engine.null_backend_instance();
        device.fail_next_starts(2);
        device.simulate_device_loss();
        testing::step_frames(engine, 1);
        CHECK(logs.count(core::log_level::WARN) == 0);
        testing::step_frames(engine, 1);
        CHECK(logs.count(core::log_level::WARN) == 1);
        CHECK(logs.contains(core::log_level::WARN, "audio device lost; opening it again every"));
        testing::step_frames(engine, 4);
        CHECK(engine.stats().deviceRestarts == 1);
        CHECK(logs.count(core::log_level::WARN) == 1);
        CHECK(logs.contains(core::log_level::INFO, "recovered after 3 attempt"));
    }

    TEST_CASE("regression - #414 the search for a device goes on for as long as it takes and writes nothing") {
        testing::log_capture logs = {};
        audio_engine engine(give_up_at_once_settings());
        null_backend &device = *engine.null_backend_instance();
        lose_device(engine, device);
        CHECK(logs.count(core::log_level::WARN) == 2);   // lost, and given up
        CHECK(logs.contains(core::log_level::WARN, "falling back to the null backend and looking for a device"));
        const u32 lines = logs.count();
        testing::step_frames(engine, MINUTE_FRAMES);
        CHECK(logs.count() == lines);
        CHECK(engine.stats().fellBackToNull);

        device.fail_next_starts(0);
        CHECK(step_until_device_returns(engine, SEARCH_FRAMES) < SEARCH_FRAMES);
        CHECK(logs.count(core::log_level::WARN) == 2);
        CHECK(logs.contains(core::log_level::INFO, "audio device found; sound plays again"));
    }

    TEST_CASE("regression - #414 a device that appears after the engine gave up plays again") {
        // The null backend that took over was the end: the game stayed silent until it was started again.
        testing::log_capture logs = {};
        audio_engine engine(give_up_at_once_settings());
        null_backend &device = *engine.null_backend_instance();
        const core::result<voice_id> loop = engine.play(testing::make_sine_pcm(440.0, 1.0), retained(true));
        CONJURE_REQUIRE_OK(loop);
        testing::step_frames(engine, 2);
        lose_device(engine, device);
        REQUIRE(engine.last_backend_error() != nullptr);
        CHECK(device.state() == device_state::STOPPED);
        CHECK(engine.stats().deviceState == device_state::RUNNING);

        device.fail_next_starts(0);
        u64 cursor = engine.voice(loop.value())->cursorFrames;
        u32 frames = 0;
        while (engine.stats().fellBackToNull && frames < SEARCH_FRAMES) {
            testing::step_frames(engine, 1);
            ++frames;
            const u64 next = engine.voice(loop.value())->cursorFrames;
            CHECK(next == (cursor + testing::FRAME_FRAMES) % 48000);   // no frame is skipped or played twice
            cursor = next;
        }
        CHECK(frames > 290);   // five seconds, not the next frame
        CHECK(frames < SEARCH_FRAMES);
        CHECK(engine.null_backend_instance() == &device);
        CHECK(engine.stats().deviceRestarts == 1);
        CHECK(engine.stats().deviceState == device_state::RUNNING);
        CHECK(engine.last_backend_error() == nullptr);

        // It is the device again in every way: its next loss is a loss like the first.
        testing::step_frames(engine, 2);
        device.simulate_device_loss();
        testing::step_frames(engine, 1);
        CHECK(engine.stats().deviceRestarts == 2);
        CHECK_FALSE(engine.stats().fellBackToNull);
    }

    TEST_CASE("regression - #414 a sound that ends during the silence has ended when the device is back") {
        testing::log_capture logs = {};
        audio_engine engine(give_up_at_once_settings());
        null_backend &device = *engine.null_backend_instance();
        const core::result<voice_id> shot = engine.play(testing::make_sine_pcm(440.0, 0.2), retained());
        CONJURE_REQUIRE_OK(shot);
        testing::step_frames(engine, 2);
        lose_device(engine, device);
        device.fail_next_starts(0);
        CHECK(testing::step_until_ended(engine, shot.value(), 30) < 30);
        CHECK(engine.stats().fellBackToNull);
        device.set_capture_frames(testing::FRAME_FRAMES);
        REQUIRE(step_until_device_returns(engine, SEARCH_FRAMES) < SEARCH_FRAMES);
        CHECK(engine.voice(shot.value())->state == voice_state::FINISHED);
        REQUIRE_FALSE(device.captured().empty());
        const stereo_peaks peaks = peaks_of(device.captured());
        CHECK(peaks.left == 0.0f);
        CHECK(peaks.right == 0.0f);
    }

    TEST_CASE("regression - #414 a streamed sound goes on on the returned device as a loaded one does") {
        testing::log_capture logs = {};
        const audio_clip streamed = streamed_clip(8.0);
        const audio_clip loaded = pcm_clip_of(streamed);
        const auto first_blocks = [](const audio_clip &clip) {
            audio_engine engine(give_up_at_once_settings());
            null_backend &device = *engine.null_backend_instance();
            const core::result<voice_id> voice = engine.play(clip, retained());
            CONJURE_REQUIRE_OK(voice);
            // A streamed voice starts a frame later than a loaded one: go by the cursor, so both are lost at the
            // same place of the clip.
            u32 frames = 0;
            while (engine.voice(voice.value())->cursorFrames < 4 * testing::FRAME_FRAMES && frames < 30) {
                testing::step_frames(engine, 1);
                ++frames;
            }
            REQUIRE(engine.voice(voice.value())->cursorFrames == 4 * testing::FRAME_FRAMES);
            lose_device(engine, device);
            device.fail_next_starts(0);
            device.set_capture_frames(3 * testing::FRAME_FRAMES);
            REQUIRE(step_until_device_returns(engine, SEARCH_FRAMES) < SEARCH_FRAMES);
            testing::step_frames(engine, 2);
            CHECK(engine.stats().underruns == 0);
            return std::vector<f32>(device.captured().begin(), device.captured().end());
        };
        const std::vector<f32> fromStream = first_blocks(streamed);
        const std::vector<f32> fromMemory = first_blocks(loaded);
        REQUIRE(fromStream.size() == static_cast<usize>(3 * testing::FRAME_FRAMES) * MIX_CHANNELS);
        REQUIRE(fromMemory.size() == fromStream.size());
        f32 largestDifference = 0.0f;
        for (usize sample = 0; sample < fromStream.size(); ++sample) {
            largestDifference = std::max(largestDifference, std::abs(fromStream[sample] - fromMemory[sample]));
        }
        CHECK(largestDifference < 1e-4f);
        CHECK(peaks_of(fromStream).left > 0.1f);
    }

    TEST_CASE("regression - #414 volumes and pauses set during the silence hold in the device's first block") {
        testing::log_capture logs = {};
        audio_settings settings = give_up_at_once_settings();
        group_desc musicDesc = {};
        musicDesc.name = core::string_id("Music");
        settings.groups.push_back(musicDesc);
        audio_engine engine(settings);
        null_backend &device = *engine.null_backend_instance();
        const group_id music = engine.find_group(core::string_id("Music"));
        REQUIRE(music.is_valid());
        play_params params = retained(true);
        params.group = music;
        const core::result<voice_id> voice = engine.play(testing::make_sine_pcm(440.0, 1.0), params);
        CONJURE_REQUIRE_OK(voice);
        testing::step_frames(engine, 2);
        lose_device(engine, device);
        device.fail_next_starts(0);

        SUBCASE("a group's gain") {
            engine.set_group_gain(music, 0.0f);
        }
        SUBCASE("a group's pause") {
            engine.set_group_paused(music, true);
        }
        SUBCASE("the pause of everything") {
            engine.set_paused(true);
        }
        testing::step_frames(engine, 10);
        device.set_capture_frames(testing::FRAME_FRAMES);
        REQUIRE(step_until_device_returns(engine, SEARCH_FRAMES) < SEARCH_FRAMES);
        REQUIRE_FALSE(device.captured().empty());
        CHECK(peaks_of(device.captured()).left == 0.0f);
        CHECK(engine.is_playing(voice.value()));
    }

    TEST_CASE("regression - #414 a found device plays silence until the engine hands the mixer over") {
        // A real device calls back on its own thread from the moment the search has opened it, while the null
        // backend still runs the mixer on the main thread.
        testing::log_capture logs = {};
        core::jobs::job_system jobs = {};
        core::jobs::job_system_desc desc = {};
        desc.workerCount = 1;
        CONJURE_REQUIRE_OK(jobs.start(desc));
        {
            audio_settings settings = give_up_at_once_settings();
            settings.jobs = &jobs;
            audio_engine engine(settings);
            null_backend &device = *engine.null_backend_instance();
            const core::result<voice_id> voice = engine.play(testing::make_sine_pcm(440.0, 1.0), retained(true));
            CONJURE_REQUIRE_OK(voice);
            testing::step_frames(engine, 2);
            lose_device(engine, device);
            device.fail_next_starts(0);

            held_worker worker(jobs);
            const u64 scheduled = jobs.stats().scheduled;
            testing::step_frames(engine, 2 * SEARCH_FRAMES);   // two intervals, and still the one search
            CHECK(jobs.stats().scheduled == scheduled + 1);
            CHECK(jobs.stats().queuedNow == 1);
            CHECK(device.state() == device_state::STOPPED);
            worker.release();
            jobs.wait_idle();
            REQUIRE(device.state() == device_state::RUNNING);
            CHECK(engine.stats().fellBackToNull);

            const u64 rendered = engine.stats().framesRendered;
            device.set_capture_frames(testing::FRAME_FRAMES);
            device.render_frames(testing::FRAME_FRAMES);
            CHECK(peaks_of(device.captured()).left == 0.0f);
            testing::step_frames(engine, 1);
            CHECK_FALSE(engine.stats().fellBackToNull);
            CHECK(engine.null_backend_instance() == &device);
            // Only the frame of the handover moved the mixer.
            CHECK(engine.stats().framesRendered == rendered + testing::FRAME_FRAMES);
            CHECK(peaks_of(device.captured()).left > 0.1f);
        }
        jobs.stop();
    }

    TEST_CASE("regression - #414 a found device may call back while the null backend mixes [parallel]") {
        testing::log_capture logs = {};
        core::jobs::job_system jobs = {};
        core::jobs::job_system_desc desc = {};
        desc.workerCount = 1;
        CONJURE_REQUIRE_OK(jobs.start(desc));
        {
            audio_settings settings = give_up_at_once_settings();
            settings.jobs = &jobs;
            audio_engine engine(settings);
            null_backend &device = *engine.null_backend_instance();
            CONJURE_REQUIRE_OK(engine.play(testing::make_sine_pcm(440.0, 1.0), retained(true)));
            testing::step_frames(engine, 2);
            lose_device(engine, device);
            device.fail_next_starts(0);
            {
                // The search runs only after the last update here, so its result is not taken yet.
                held_worker worker(jobs);
                testing::step_frames(engine, SEARCH_FRAMES);
                REQUIRE(jobs.stats().queuedNow == 1);
            }
            REQUIRE(device.state() == device_state::RUNNING);
            REQUIRE(engine.stats().fellBackToNull);   // the next update takes the result

            device.set_capture_frames(64 * testing::FRAME_FRAMES);
            null_backend &standIn = *engine.null_backend_instance();
            {
                core::jobs::dedicated_thread deviceThread("audio-device", [&device](std::stop_token) {
                    for (u32 block = 0; block < 64; ++block) {
                        device.render_frames(testing::FRAME_FRAMES);
                    }
                });
                for (u32 block = 0; block < 64; ++block) {
                    standIn.render_frames(testing::FRAME_FRAMES);
                }
                deviceThread.join();
            }
            CHECK(peaks_of(device.captured()).left == 0.0f);
            testing::step_frames(engine, 1);
            CHECK_FALSE(engine.stats().fellBackToNull);
        }
        jobs.stop();
    }

    TEST_CASE("regression - #414 select_device ends the silence when a device opens") {
        testing::log_capture logs = {};
        audio_engine engine(give_up_at_once_settings());
        null_backend &device = *engine.null_backend_instance();
        const core::result<voice_id> voice = engine.play(testing::make_sine_pcm(440.0, 1.0), retained(true));
        CONJURE_REQUIRE_OK(voice);
        testing::step_frames(engine, 2);
        lose_device(engine, device);

        SUBCASE("the named one") {
            device.fail_next_starts(0);
            CONJURE_REQUIRE_OK(engine.select_device("Headset"));
            CHECK(engine.settings().deviceName == "Headset");
            CHECK_FALSE(engine.stats().fellBackToNull);
        }
        SUBCASE("the one from before, when the named one fails") {
            device.fail_next_starts(1);
            CONJURE_CHECK_ERROR(engine.select_device("Headset"), audio_error::DEVICE_START_FAILED);
            CHECK(engine.settings().deviceName.empty());
            CHECK_FALSE(engine.stats().fellBackToNull);
        }
        SUBCASE("none, and the search goes on") {
            const u32 warnings = logs.count(core::log_level::WARN);
            CONJURE_CHECK_ERROR(engine.select_device("Headset"), audio_error::DEVICE_START_FAILED);
            CHECK(engine.settings().deviceName.empty());
            CHECK(engine.stats().fellBackToNull);
            CHECK(engine.last_backend_error() != nullptr);
            CHECK(logs.count(core::log_level::WARN) == warnings);
            CHECK(engine.null_backend_instance() != &device);
            device.fail_next_starts(0);
            CHECK(step_until_device_returns(engine, SEARCH_FRAMES) < SEARCH_FRAMES);
        }
        CHECK(engine.null_backend_instance() == &device);
        CHECK(engine.last_backend_error() == nullptr);
        CHECK(engine.stats().deviceRestarts == 1);
        const u64 cursor = engine.voice(voice.value())->cursorFrames;
        testing::step_frames(engine, 1);
        CHECK(engine.voice(voice.value())->cursorFrames == (cursor + testing::FRAME_FRAMES) % 48000);
    }

    TEST_CASE("regression - #414 a queued search opens nothing for select_device and runs for enumerate_devices") {
        testing::log_capture logs = {};
        core::jobs::job_system jobs = {};
        core::jobs::job_system_desc desc = {};
        desc.workerCount = 1;
        CONJURE_REQUIRE_OK(jobs.start(desc));
        {
            audio_settings settings = give_up_at_once_settings();
            settings.jobs = &jobs;
            audio_engine engine(settings);
            null_backend &device = *engine.null_backend_instance();
            lose_device(engine, device);
            held_worker worker(jobs);
            testing::step_frames(engine, SEARCH_FRAMES);
            REQUIRE(jobs.stats().queuedNow == 1);

            SUBCASE("select_device") {
                // The one start that fails is the named device's. A search that still ran would use it up, and the
                // selection would succeed.
                device.fail_next_starts(1);
                CONJURE_CHECK_ERROR(engine.select_device("Headset"), audio_error::DEVICE_START_FAILED);
                CHECK(engine.settings().deviceName.empty());
                CHECK(engine.stats().deviceRestarts == 1);   // the old device, opened again
                CHECK(jobs.stats().queuedNow == 0);
            }
            SUBCASE("enumerate_devices") {
                device.fail_next_starts(0);
                CONJURE_REQUIRE_OK(engine.enumerate_devices());
                CHECK(jobs.stats().queuedNow == 0);
                CHECK(device.state() == device_state::RUNNING);
                CHECK(engine.stats().fellBackToNull);
                testing::step_frames(engine, 1);
                CHECK(engine.stats().deviceRestarts == 1);
            }
            CHECK_FALSE(engine.stats().fellBackToNull);
            CHECK(engine.null_backend_instance() == &device);
        }
        jobs.stop();
    }

    TEST_CASE("regression - #414 a search that is still queued ends with the engine") {
        testing::log_capture logs = {};
        core::jobs::job_system jobs = {};
        core::jobs::job_system_desc desc = {};
        desc.workerCount = 1;
        CONJURE_REQUIRE_OK(jobs.start(desc));
        {
            std::atomic<u32> starts = 0;
            std::optional<held_worker> worker = std::nullopt;
            {
                audio_settings settings = give_up_at_once_settings();
                settings.jobs = &jobs;
                audio_engine engine(settings);
                null_backend &device = *engine.null_backend_instance();
                lose_device(engine, device);
                worker.emplace(jobs);
                device.count_starts_in(starts);
                testing::step_frames(engine, SEARCH_FRAMES);
                REQUIRE(jobs.stats().queuedNow == 1);
            }
            CHECK(jobs.stats().queuedNow == 0);
            CHECK(starts.load() == 0);   // closing the game opens no device
        }
        jobs.stop();
    }

    TEST_CASE("audio_engine - an engine that asked for the null backend looks for no device") {
        testing::log_capture logs = {};
        core::jobs::job_system jobs = {};
        core::jobs::job_system_desc desc = {};
        desc.workerCount = 1;
        CONJURE_REQUIRE_OK(jobs.start(desc));
        {
            audio_settings settings = testing::null_settings();
            settings.jobs = &jobs;
            SUBCASE("by its settings") {}
            SUBCASE("by settings that are invalid") {
                logs.allow_errors();
                settings.backend = audio_backend_kind::AUTO;   // only the invalid setting leads to the null backend
                settings.periodFrames = 0;
            }
            audio_engine engine(settings);
            null_backend *const backend = engine.null_backend_instance();
            REQUIRE(backend != nullptr);
            const u64 scheduled = jobs.stats().scheduled;
            testing::step_frames(engine, MINUTE_FRAMES);
            CHECK(jobs.stats().scheduled == scheduled);
            CHECK(engine.null_backend_instance() == backend);
            CHECK_FALSE(engine.stats().fellBackToNull);
            CHECK(engine.stats().deviceRestarts == 0);
        }
        jobs.stop();
    }

    TEST_CASE("regression - audio review 2 a streamed clip that fails to open releases its stream slot") {
        testing::log_capture logs = {};
        audio_engine engine(testing::null_settings());
        const audio_clip garbage = undecodable_streamed_clip();
        REQUIRE(garbage.is_valid());
        for (u32 attempt = 0; attempt < MAX_STREAMING_VOICES; ++attempt) {
            CAPTURE(attempt);
            CONJURE_CHECK_ERROR(engine.play(garbage, retained()), audio_error::DECODE_FAILED);
        }
        CHECK(engine.stats().streamingVoices == 0);
        CHECK(engine.active_voice_count() == 0);
        CHECK(engine.stats().voicesDropped == MAX_STREAMING_VOICES);

        const audio_clip valid = streamed_clip(0.1);
        const core::result<voice_id> voice = engine.play(valid, retained());
        CONJURE_REQUIRE_OK(voice);
        CHECK(engine.stats().streamingVoices == 1);
        testing::step_until_ended(engine, voice.value(), 20);
        CHECK(engine.voice(voice.value())->state == voice_state::FINISHED);
    }

    TEST_CASE("regression - audio review 5 a streamed seek while a decode job is in flight lands at the target") {
        testing::log_capture logs = {};
        core::jobs::job_system jobs = {};
        core::jobs::job_system_desc desc = {};
        desc.workerCount = 2;
        CONJURE_REQUIRE_OK(jobs.start(desc));
        {
            audio_settings settings = testing::null_settings();
            settings.jobs = &jobs;
            audio_engine engine(settings);
            const audio_clip clip = streamed_clip(0.5);
            const core::result<voice_id> voice = engine.play(clip, retained());
            CONJURE_REQUIRE_OK(voice);
            engine.seek(voice.value(), 0.25);   // the first decode job may still be writing the ring
            bool started = false;
            u64 firstCursor = 0;
            (void) testing::step_until_ended_paced(engine, voice.value(), STREAMING_TIMEOUT, [&] {
                if (!started && engine.voice(voice.value())->state == voice_state::PLAYING) {
                    started = true;
                    firstCursor = engine.voice(voice.value())->cursorFrames;
                }
            });
            CHECK(started);
            CHECK(firstCursor >= 12000);
            CHECK(firstCursor < 24000);
            CHECK(engine.voice(voice.value())->state == voice_state::FINISHED);
            CHECK(engine.voice(voice.value())->cursorFrames == 24000);
        }
        jobs.stop();
    }

    TEST_CASE("regression - audio review 5 a streamed seek right after a primed play resumes at the target") {
        // The interleaving the paced case above meets only under load, made certain: with no workers
        // every decode job runs inline, so the first chunk is in the ring before play() returns and the
        // voice starts from frame 0. The seek then pauses it, refills the ring from frame 12000 and sends
        // SEEK with RESUME. The update that reports PLAYING again must report the target, not the cursor
        // the mixer published before it applied that SEEK, and nothing from frame 0 may be heard.
        testing::log_capture logs = {};
        core::jobs::job_system jobs = {};
        core::jobs::job_system_desc desc = {};
        desc.workerCount = 0;
        CONJURE_REQUIRE_OK(jobs.start(desc));
        const audio_clip streamed = streamed_clip(0.5);
        std::vector<f32> heard = {};
        {
            audio_settings settings = testing::null_settings();
            settings.jobs = &jobs;
            audio_engine engine(settings);
            null_backend &backend = *engine.null_backend_instance();
            backend.set_capture_frames(60 * testing::FRAME_FRAMES);
            const core::result<voice_id> voice = engine.play(streamed, retained());
            CONJURE_REQUIRE_OK(voice);
            REQUIRE(engine.voice(voice.value())->state == voice_state::PLAYING);   // primed inside play()
            REQUIRE(engine.voice(voice.value())->cursorFrames == 0);
            engine.seek(voice.value(), 0.25);
            u32 frames = 0;
            bool started = false;
            u64 firstCursor = 0;
            while (engine.is_playing(voice.value()) && frames < 60) {
                engine.update(testing::FRAME_SECONDS);
                engine.end_frame();
                ++frames;
                if (!started && engine.voice(voice.value())->state == voice_state::PLAYING) {
                    started = true;
                    firstCursor = engine.voice(voice.value())->cursorFrames;
                }
            }
            CHECK(started);
            CHECK(firstCursor == 12000);
            CHECK(engine.voice(voice.value())->state == voice_state::FINISHED);
            CHECK(engine.voice(voice.value())->cursorFrames == 24000);
            CHECK(engine.stats().underruns == 0);
            heard.assign(backend.captured().begin(), backend.captured().end());
        }
        jobs.stop();

        audio_engine pcmEngine(testing::null_settings());
        play_params params = retained();
        params.startSeconds = 0.25;
        const core::result<voice_id> pcmVoice = pcmEngine.play(pcm_clip_of(streamed), params);
        CONJURE_REQUIRE_OK(pcmVoice);
        const std::vector<f32> reference = render_whole(pcmEngine, pcmVoice.value(), 60);

        // The first update renders PLAY and PAUSE together (silence); the voice resumes at the second.
        const usize pausedSamples = static_cast<usize>(testing::FRAME_FRAMES) * MIX_CHANNELS;
        const usize tailSamples = static_cast<usize>(12000) * MIX_CHANNELS;
        REQUIRE(heard.size() >= pausedSamples + tailSamples);
        REQUIRE(reference.size() >= tailSamples);
        CHECK(testing::peak_of(reference) > 0.3f);
        usize leaked = 0;
        for (usize index = 0; index < pausedSamples; ++index) {
            if (heard[index] != 0.0f) {
                ++leaked;
            }
        }
        CHECK(leaked == 0);
        usize mismatches = 0;
        for (usize index = 0; index < tailSamples; ++index) {
            if (heard[pausedSamples + index] != reference[index]) {
                ++mismatches;
            }
        }
        CHECK(mismatches == 0);
    }

    TEST_CASE("regression - audio review 5 voice() reports a PCM seek target before the mixer applies it") {
        testing::log_capture logs = {};
        audio_engine engine(testing::null_settings());
        const core::result<voice_id> voice = engine.play(testing::make_sine_pcm(440.0, 1.0), retained());
        CONJURE_REQUIRE_OK(voice);
        testing::step_frames(engine, 2);
        REQUIRE(engine.voice(voice.value())->cursorFrames == 1600);
        engine.seek(voice.value(), 0.5);
        CHECK(engine.voice(voice.value())->cursorFrames == 24000);   // the SEEK is still in the command ring
        testing::step_frames(engine, 1);
        CHECK(engine.voice(voice.value())->cursorFrames == 24000 + 800);
    }

    TEST_CASE("regression - audio review 5 stop during a pending streamed seek stays stopping") {
        // The mixer applies the seek's PAUSE but not yet the STOP behind it (a device thread between
        // the two commands), then an update without a block runs the seek state machine: it must
        // drop the seek instead of resetting the ring and resuming a voice that is stopping.
        testing::log_capture logs = {};
        audio_engine engine(testing::null_settings());
        const core::result<voice_id> voice = engine.play(streamed_clip(0.5), retained());
        CONJURE_REQUIRE_OK(voice);
        testing::step_frames(engine, 1);
        REQUIRE(engine.voice(voice.value())->state == voice_state::PLAYING);
        engine.seek(voice.value(), 0.25);
        engine.null_backend_instance()->render_frames(16);
        engine.stop(voice.value());
        REQUIRE(engine.voice(voice.value())->state == voice_state::STOPPING);
        engine.update(0.0f);   // drains PAUSED; renders nothing, so the STOP is still in the ring
        engine.end_frame();
        CHECK(engine.voice(voice.value())->state == voice_state::STOPPING);
        testing::step_frames(engine, 1);   // the STOP reaches a paused voice: it ends at once
        CHECK(engine.voice(voice.value())->state == voice_state::STOPPED);
        CHECK(engine.voice(voice.value())->cursorFrames < 12000);
    }

    TEST_CASE("regression - audio review 5 pause and seek in the same frame reset the stream after the mixer paused") {
        testing::log_capture logs = {};
        audio_engine engine(testing::null_settings());
        const audio_clip clip = streamed_clip(0.5);
        const core::result<voice_id> voice = engine.play(clip, retained());
        CONJURE_REQUIRE_OK(voice);
        testing::step_frames(engine, 2);
        engine.pause(voice.value());
        engine.seek(voice.value(), 0.25);   // PAUSE is still travelling through the command ring
        testing::step_frames(engine, 2);
        CHECK(engine.voice(voice.value())->state == voice_state::PAUSED);
        CHECK(engine.voice(voice.value())->cursorFrames == 12000);
        testing::step_frames(engine, 2);
        CHECK(engine.voice(voice.value())->cursorFrames == 12000);

        engine.resume(voice.value());
        testing::step_frames(engine, 1);
        CHECK(engine.voice(voice.value())->state == voice_state::PLAYING);
        CHECK(engine.voice(voice.value())->cursorFrames == 12800);
        testing::step_until_ended(engine, voice.value(), 40);
        CHECK(engine.voice(voice.value())->cursorFrames == 24000);
        CHECK(engine.stats().underruns == 0);
    }

    TEST_CASE("regression - audio review 5 a streamed voice waiting for a stolen slot seeks before it starts") {
        testing::log_capture logs = {};
        audio_engine engine(testing::null_settings());
        const std::shared_ptr<const pcm_buffer> filler = testing::make_sine_pcm(440.0, 2.0, 0.01f);
        play_params fillerParams = {};
        fillerParams.loop = true;   // one-shot loops are stealable
        for (u32 index = 0; index < MAX_VOICES; ++index) {
            CAPTURE(index);
            CONJURE_REQUIRE_OK(engine.play(filler, fillerParams));
        }
        testing::step_frames(engine, 1);

        play_params params = retained();
        params.priority = 200;
        const core::result<voice_id> voice = engine.play(streamed_clip(0.5), params);
        CONJURE_REQUIRE_OK(voice);
        CHECK(engine.voice(voice.value())->state == voice_state::PRIMING);
        engine.seek(voice.value(), 0.25);
        testing::step_frames(engine, 2);   // the victim fades out and the streamed voice takes its slot
        CHECK(engine.voice(voice.value())->state == voice_state::PLAYING);
        const u64 cursor = engine.voice(voice.value())->cursorFrames;
        CHECK(cursor >= 12000);
        CHECK(cursor <= 12000 + 2 * testing::FRAME_FRAMES);
        const u32 frames = testing::step_until_ended(engine, voice.value(), 40);
        CHECK(frames <= 16);
        CHECK(engine.voice(voice.value())->cursorFrames == 24000);
    }

    TEST_CASE("regression - audio review 8 stopping a paused voice stays silent and reports STOPPED") {
        testing::log_capture logs = {};
        audio_engine engine(testing::null_settings());
        null_backend &backend = *engine.null_backend_instance();
        const core::result<voice_id> voice = engine.play(testing::make_sine_pcm(440.0, 1.0, 1.0f), retained(true));
        CONJURE_REQUIRE_OK(voice);
        testing::step_frames(engine, 2);
        engine.pause(voice.value());
        testing::step_frames(engine, 1);
        backend.set_capture_frames(2 * testing::FRAME_FRAMES);
        testing::step_frames(engine, 1);
        CHECK(testing::peak_of(backend.captured()) == doctest::Approx(0.0));

        engine.stop(voice.value());
        testing::step_frames(engine, 1);
        CHECK(testing::peak_of(backend.captured()) == doctest::Approx(0.0));
        CHECK(engine.voice(voice.value())->state == voice_state::STOPPED);
        CHECK(engine.finished_voices().size() == 1);
        CHECK(testing::slot_stats(engine, 0).state == voice_state::STOPPED);
    }

    TEST_CASE("regression - audio review 9 set_spatial on a stereo voice switches the downmix and pan law") {
        testing::log_capture logs = {};
        audio_engine engine(testing::null_settings());
        null_backend &backend = *engine.null_backend_instance();
        const core::result<voice_id> voice = engine.play(make_unbalanced_stereo(), retained(true));
        CONJURE_REQUIRE_OK(voice);
        testing::step_frames(engine, 2);
        backend.set_capture_frames(testing::FRAME_FRAMES);
        testing::step_frames(engine, 1);
        stereo_peaks flat = peaks_of(backend.captured());
        CHECK(flat.left == doctest::Approx(0.8).epsilon(0.01));
        CHECK(flat.right == doctest::Approx(0.2).epsilon(0.01));

        // At the listener position a spatial voice is centred: mono 0.5 through constant power.
        engine.set_spatial(voice.value(), true);
        testing::step_frames(engine, 3);
        backend.set_capture_frames(testing::FRAME_FRAMES);
        testing::step_frames(engine, 1);
        const f32 centred = 0.5f * std::cos(math::QUARTER_PI);
        const stereo_peaks spatial = peaks_of(backend.captured());
        CHECK(spatial.left == doctest::Approx(static_cast<f64>(centred)).epsilon(0.01));
        CHECK(spatial.right == doctest::Approx(static_cast<f64>(centred)).epsilon(0.01));
        CHECK(engine.voice(voice.value())->spatial);

        engine.set_spatial(voice.value(), false);
        testing::step_frames(engine, 3);
        backend.set_capture_frames(testing::FRAME_FRAMES);
        testing::step_frames(engine, 1);
        flat = peaks_of(backend.captured());
        CHECK(flat.left == doctest::Approx(0.8).epsilon(0.01));
        CHECK(flat.right == doctest::Approx(0.2).epsilon(0.01));
    }

    /*-----------------------------------------------------------------------*/
    // Regressions from the code sweep

    TEST_CASE("regression - code sweep F022 a voice released while frozen is erased and makes no sound later") {
        testing::log_capture logs = {};
        audio_engine engine(testing::null_settings());
        group_desc musicDesc = {};
        musicDesc.name = core::string_id("Music");
        const core::result<group_id> music = engine.create_group(musicDesc);
        CONJURE_REQUIRE_OK(music);
        play_params params = retained(true);
        params.group = music.value();
        const core::result<voice_id> voice = engine.play(testing::make_sine_pcm(440.0, 1.0, 1.0f), params);
        CONJURE_REQUIRE_OK(voice);
        testing::step_frames(engine, 2);

        bool masterPause = false;
        SUBCASE("under the master pause") {
            masterPause = true;
        }
        SUBCASE("in a paused group") {
            masterPause = false;
        }
        if (masterPause) {
            engine.set_paused(true);
        } else {
            engine.set_group_paused(music.value(), true);
        }
        engine.release(voice.value());
        testing::step_frames(engine, 1);
        CHECK_FALSE(engine.is_valid(voice.value()));
        CHECK(engine.active_voice_count() == 0);
        CHECK(engine.stats().activeVoices == 0);
        CHECK(testing::slot_stats(engine, 0).state == voice_state::STOPPED);

        null_backend &backend = *engine.null_backend_instance();
        if (masterPause) {
            engine.set_paused(false);
        } else {
            engine.set_group_paused(music.value(), false);
        }
        backend.set_capture_frames(2 * testing::FRAME_FRAMES);
        testing::step_frames(engine, 2);
        CHECK(testing::peak_of(backend.captured()) == doctest::Approx(0.0));
        CHECK(testing::slot_stats(engine, 0).state == voice_state::STOPPED);
    }

    TEST_CASE("regression - code sweep F022 a voice stolen under the master pause frees its slot for the new voice") {
        testing::log_capture logs = {};
        audio_engine engine(testing::null_settings());
        fill_mixer_with_stealable_voices(engine);
        engine.set_paused(true);

        play_params params = retained();
        params.priority = 200;
        const core::result<voice_id> voice = engine.play(testing::make_sine_pcm(440.0, 1.0), params);
        CONJURE_REQUIRE_OK(voice);
        CHECK(engine.voice(voice.value())->state == voice_state::PRIMING);
        testing::step_frames(engine, 2);
        CHECK(engine.voice(voice.value())->state == voice_state::PLAYING);
        CHECK(engine.voice(voice.value())->cursorFrames == 0);   // frozen with everything else

        engine.set_paused(false);
        testing::step_frames(engine, 1);
        CHECK(engine.voice(voice.value())->cursorFrames == testing::FRAME_FRAMES);
    }

    TEST_CASE("regression - code sweep F023 resume before a startPaused voice reaches the mixer starts it playing") {
        testing::log_capture logs = {};
        audio_engine engine(testing::null_settings());
        fill_mixer_with_stealable_voices(engine);

        // Both voices wait in PRIMING for a stolen slot; only the first is resumed meanwhile.
        play_params params = retained();
        params.priority = 200;
        params.startPaused = true;
        const core::result<voice_id> resumed = engine.play(testing::make_sine_pcm(440.0, 1.0), params);
        const core::result<voice_id> paused = engine.play(testing::make_sine_pcm(440.0, 1.0), params);
        CONJURE_REQUIRE_OK(resumed);
        CONJURE_REQUIRE_OK(paused);
        CHECK(engine.voice(resumed.value())->state == voice_state::PRIMING);
        CHECK(engine.voice(paused.value())->state == voice_state::PRIMING);
        engine.resume(resumed.value());

        testing::step_frames(engine, 2);   // the victims fade out, then both voices take their slots
        CHECK(engine.voice(resumed.value())->state == voice_state::PLAYING);
        CHECK(engine.voice(paused.value())->state == voice_state::PAUSED);
        const u64 resumedCursor = engine.voice(resumed.value())->cursorFrames;
        testing::step_frames(engine, 1);
        CHECK(engine.voice(resumed.value())->cursorFrames == resumedCursor + testing::FRAME_FRAMES);
        CHECK(engine.voice(paused.value())->cursorFrames == 0);
        CHECK(engine.voice(paused.value())->state == voice_state::PAUSED);
    }

    TEST_CASE("audio_engine - #220 a streamed voice reports the playable frames even with an old clip length") {
        audio_engine engine(testing::null_settings());
        const auto voice = engine.play(old_streamed_wav(), retained(true));
        CONJURE_REQUIRE_OK(voice);
        testing::step_frames(engine, 20);
        const auto info = engine.voice(voice.value());
        REQUIRE(info.has_value());
        CHECK(info->clipFrames == 12000);
        CHECK(info->cursorFrames == 20 * testing::FRAME_FRAMES - 12000);
        CHECK(engine.stats().loops == 1);
    }

    TEST_CASE("regression - code sweep F325 a failed streamed seek reports the frame audio resumes from") {
        testing::log_capture logs = {};
        audio_engine engine(testing::null_settings());
        const auto cut = truncated_streamed_clip();
        REQUIRE(cut.clip.is_valid());
        const core::result<voice_id> voice = engine.play(cut.clip, retained());
        CONJURE_REQUIRE_OK(voice);
        testing::step_frames(engine, 2);
        CHECK(engine.voice(voice.value())->cursorFrames == 2 * testing::FRAME_FRAMES);

        // The decoder has already read every frame the cut contains.
        engine.seek(voice.value(), 0.9);
        testing::step_frames(engine, 3);
        CHECK(logs.contains(core::log_level::WARN, cut.resumeWarning));
        const std::optional<voice_info> info = engine.voice(voice.value());
        REQUIRE(info.has_value());
        CHECK(info->state == voice_state::FINISHED);
        CHECK(info->cursorFrames == cut.playableFrames);
    }

    TEST_CASE("regression - code sweep F325 a second streamed seek during the first refill lands at its target") {
        testing::log_capture logs = {};
        core::jobs::job_system jobs = {};
        core::jobs::job_system_desc desc = {};
        desc.workerCount = 1;
        CONJURE_REQUIRE_OK(jobs.start(desc));
        {
            audio_settings settings = testing::null_settings();
            settings.jobs = &jobs;
            audio_engine engine(settings);
            const core::result<voice_id> voice = engine.play(streamed_clip(0.5), retained());
            CONJURE_REQUIRE_OK(voice);
            const u32 primingFrames = step_until_primed(engine, jobs, voice.value(), 2000);
            CAPTURE(primingFrames);
            REQUIRE(engine.voice(voice.value())->state == voice_state::PLAYING);

            // Hold the only worker so the refill that follows the first seek stays queued: the voice
            // is then waiting for its primed chunk when the second seek arrives.
            jobs.wait_idle();
            held_worker worker(jobs);
            engine.seek(voice.value(), 0.1);
            testing::step_frames(engine, 1);   // PAUSE acknowledged, ring reset to 4800, refill queued
            engine.seek(voice.value(), 0.4);
            worker.release();
            jobs.wait_idle();   // the refill from 0.1 is now in the ring

            // Each refill lands before the next block renders, so a late worker cannot drain the ring.
            u32 frames = 0;
            while (engine.is_playing(voice.value()) && frames < 2000) {
                jobs.wait_idle();
                testing::step_frames(engine, 1);
                ++frames;
            }
            CHECK(frames < 2000);
            CHECK(engine.voice(voice.value())->state == voice_state::FINISHED);
            // From 0.4 s the clip has 4800 frames left; audio refilled from 0.1 s would run 14400 past the end.
            CHECK(engine.voice(voice.value())->cursorFrames == 24000);
            CHECK(engine.stats().underruns == 0);
        }
        jobs.stop();
    }

    TEST_CASE("audio_engine - a streamed voice stays PRIMING for as many frames as its first decode job waits") {
        // The interleaving a loaded machine produces now and then, made certain (code sweep FT9): the first chunk
        // of a streamed voice is decoded on a worker that does not run for 2000 frames, so no frame count bounds
        // the wait for it. The voice waits silently in PRIMING all that time. Then the worker is let go only by
        // a LOW job queued behind the NORMAL decode job, so nothing runs either of them unless step_until_primed
        // drains the queue before its frame: this pins that drain, and that the voice starts on the first frame
        // after the chunk has landed.
        testing::log_capture logs = {};
        core::jobs::job_system jobs = {};
        core::jobs::job_system_desc desc = {};
        desc.workerCount = 1;
        CONJURE_REQUIRE_OK(jobs.start(desc));
        {
            audio_settings settings = testing::null_settings();
            settings.jobs = &jobs;
            audio_engine engine(settings);
            held_worker worker(jobs);
            const core::result<voice_id> voice = engine.play(streamed_clip(0.5), retained());
            CONJURE_REQUIRE_OK(voice);
            testing::step_frames(engine, 2000);
            std::optional<voice_info> info = engine.voice(voice.value());
            REQUIRE(info.has_value());
            CHECK(info->state == voice_state::PRIMING);
            CHECK(info->cursorFrames == 0);
            CHECK(engine.stats().underruns == 0);

            const core::jobs::job_priority behindDecode = core::jobs::job_priority::LOW;
            const core::jobs::job_handle releaser = jobs.schedule([&worker] { worker.let_go(); }, behindDecode);
            const u32 frames = step_until_primed(engine, jobs, voice.value(), 2000);
            CHECK(frames == 1);
            info = engine.voice(voice.value());
            REQUIRE(info.has_value());
            CHECK(info->state == voice_state::PLAYING);
            CHECK(info->cursorFrames == 0);
            testing::step_frames(engine, 1);
            info = engine.voice(voice.value());
            REQUIRE(info.has_value());
            CHECK(info->cursorFrames == testing::FRAME_FRAMES);
            CHECK(engine.stats().underruns == 0);
            jobs.wait(releaser);   // already complete when the drain ran it
        }
        jobs.stop();
    }

    TEST_CASE("regression - code sweep F324 a streamed voice at pitch 4 does not underrun at 30 updates a second") {
        // At pitch 4 a voice reads 6400 clip frames in every 1 / 30 s update. One 4096-frame chunk per update
        // cannot keep up with that; a decode job that fills the ring can.
        testing::log_capture logs = {};
        core::jobs::job_system jobs = {};
        core::jobs::job_system_desc desc = {};
        desc.workerCount = 1;
        CONJURE_REQUIRE_OK(jobs.start(desc));
        {
            audio_settings settings = testing::null_settings();
            settings.jobs = &jobs;
            audio_engine engine(settings);
            play_params params = retained();
            params.pitch = 4.0f;
            const core::result<voice_id> voice = engine.play(streamed_clip(4.0), params);
            CONJURE_REQUIRE_OK(voice);
            const u32 primingFrames = step_until_primed(engine, jobs, voice.value(), 2000);
            CAPTURE(primingFrames);
            REQUIRE(engine.voice(voice.value())->state == voice_state::PLAYING);
            const u64 startCursor = engine.voice(voice.value())->cursorFrames;

            constexpr u32 UPDATES = 12;
            constexpr u64 FRAMES_PER_UPDATE = 6400;   // 1600 output frames at four clip frames each
            for (u32 update = 0; update < UPDATES; ++update) {
                jobs.wait_idle();   // the refill the last update scheduled has landed
                engine.update(1.0f / 30.0f);
                engine.end_frame();
            }
            CHECK(engine.stats().underruns == 0);
            CHECK(engine.voice(voice.value())->cursorFrames == startCursor + UPDATES * FRAMES_PER_UPDATE);
            CHECK(engine.is_playing(voice.value()));
        }
        jobs.stop();
    }

    TEST_CASE("regression - code sweep F324 a streamed seek is decoded by the decode job, not by update") {
        // A seek in a compressed stream decodes its way to the target, and update() did that itself. This clip
        // refuses the seek, and the warning about it tells when the decoder was asked: while the only worker is
        // held, it may not have been.
        testing::log_capture logs = {};
        core::jobs::job_system jobs = {};
        core::jobs::job_system_desc desc = {};
        desc.workerCount = 1;
        CONJURE_REQUIRE_OK(jobs.start(desc));
        {
            audio_settings settings = testing::null_settings();
            settings.jobs = &jobs;
            audio_engine engine(settings);
            const auto cut = truncated_streamed_clip();
            const core::result<voice_id> voice = engine.play(cut.clip, retained());
            CONJURE_REQUIRE_OK(voice);
            const u32 primingFrames = step_until_primed(engine, jobs, voice.value(), 2000);
            CAPTURE(primingFrames);
            REQUIRE(engine.voice(voice.value())->state == voice_state::PLAYING);
            jobs.wait_idle();

            held_worker worker(jobs);
            engine.seek(voice.value(), 0.9);
            testing::step_frames(engine, 3);   // the mixer paused the voice and the ring was reset
            CHECK(jobs.stats().queuedNow == 1);
            CHECK_FALSE(logs.contains(core::log_level::WARN, cut.seekFailure));

            // Nor may this thread pick the seek up while it waits for another job of the frame.
            const core::jobs::job_handle stage = jobs.schedule([]() {});
            jobs.wait(stage);
            CHECK(jobs.stats().queuedNow == 1);
            CHECK_FALSE(logs.contains(core::log_level::WARN, cut.seekFailure));

            worker.release();
            u32 frames = 0;
            while (engine.is_playing(voice.value()) && frames < 2000) {
                jobs.wait_idle();
                testing::step_frames(engine, 1);
                ++frames;
            }
            CHECK(frames < 2000);
            CHECK(logs.contains(core::log_level::WARN, cut.resumeWarning));
            CHECK(engine.voice(voice.value())->state == voice_state::FINISHED);
            CHECK(engine.voice(voice.value())->cursorFrames == cut.playableFrames);
        }
        jobs.stop();
    }

    TEST_CASE("regression - code sweep F324 a streamed voice's start offset is sought by the decode job, not by play") {
        testing::log_capture logs = {};
        core::jobs::job_system jobs = {};
        core::jobs::job_system_desc desc = {};
        desc.workerCount = 1;
        CONJURE_REQUIRE_OK(jobs.start(desc));
        {
            audio_settings settings = testing::null_settings();
            settings.jobs = &jobs;
            audio_engine engine(settings);
            held_worker worker(jobs);
            play_params params = retained();
            params.startSeconds = 0.9;   // past the bytes the clip has: the seek fails, and warns
            const core::result<voice_id> voice = engine.play(truncated_streamed_clip().clip, params);
            CONJURE_REQUIRE_OK(voice);
            testing::step_frames(engine, 2);
            CHECK(jobs.stats().queuedNow == 1);
            CHECK_FALSE(logs.contains(core::log_level::WARN, "could not seek to its start"));
            CHECK(engine.voice(voice.value())->state == voice_state::PRIMING);

            worker.release();
            u32 frames = 0;
            while (engine.is_playing(voice.value()) && frames < 2000) {
                jobs.wait_idle();
                testing::step_frames(engine, 1);
                ++frames;
            }
            CHECK(frames < 2000);
            CHECK(logs.contains(core::log_level::WARN, "could not seek to its start"));
            CHECK(engine.voice(voice.value())->state == voice_state::FINISHED);
            CHECK(engine.stats().underruns == 0);
        }
        jobs.stop();
    }

    TEST_CASE("audio_engine - a streamed voice with a start offset starts there once its decode job has run") {
        testing::log_capture logs = {};
        core::jobs::job_system jobs = {};
        core::jobs::job_system_desc desc = {};
        desc.workerCount = 1;
        CONJURE_REQUIRE_OK(jobs.start(desc));
        {
            audio_settings settings = testing::null_settings();
            settings.jobs = &jobs;
            audio_engine engine(settings);
            held_worker worker(jobs);
            play_params params = retained();
            params.startSeconds = 0.25;
            const core::result<voice_id> voice = engine.play(streamed_clip(0.5), params);
            CONJURE_REQUIRE_OK(voice);
            testing::step_frames(engine, 3);
            CHECK(engine.voice(voice.value())->state == voice_state::PRIMING);
            CHECK(engine.stats().underruns == 0);

            worker.release();
            const u32 primingFrames = step_until_primed(engine, jobs, voice.value(), 2000);
            CAPTURE(primingFrames);
            REQUIRE(engine.voice(voice.value())->state == voice_state::PLAYING);
            CHECK(engine.voice(voice.value())->cursorFrames == 12000);
            u32 frames = 0;
            while (engine.is_playing(voice.value()) && frames < 2000) {
                jobs.wait_idle();
                testing::step_frames(engine, 1);
                ++frames;
            }
            CHECK(frames == 15);   // 12000 frames are left, 800 a frame
            CHECK(engine.voice(voice.value())->state == voice_state::FINISHED);
            CHECK(engine.voice(voice.value())->cursorFrames == 24000);
            CHECK(engine.stats().underruns == 0);
        }
        jobs.stop();
    }

    /*-----------------------------------------------------------------------*/
    // Mixer slot reservations (code sweep F024)

    TEST_CASE("regression - code sweep F024 a voice waiting for a stolen slot is not overtaken by a loading stream") {
        testing::log_capture logs = {};
        core::jobs::job_system jobs = {};
        core::jobs::job_system_desc desc = {};
        desc.workerCount = 1;
        CONJURE_REQUIRE_OK(jobs.start(desc));
        {
            audio_settings settings = testing::null_settings();
            settings.jobs = &jobs;
            audio_engine engine(settings);

            // The only worker is held, so the stream's first chunk stays queued and the voice waits in PRIMING
            // while the mixer fills up behind it.
            held_worker worker(jobs);
            const core::result<voice_id> stream = engine.play(streamed_clip(0.5), retained(true));
            CONJURE_REQUIRE_OK(stream);
            fill_mixer_with_stealable_voices(engine);
            REQUIRE(engine.voice(stream.value())->state == voice_state::PRIMING);

            play_params important = retained(true);
            important.priority = 200;
            const core::result<voice_id> stealer = engine.play(testing::make_sine_pcm(440.0, 2.0, 0.01f), important);
            CONJURE_REQUIRE_OK(stealer);
            REQUIRE(engine.voice(stealer.value())->state == voice_state::PRIMING);

            // The chunk lands before the mixer acknowledges the stolen voice's end, so both waiting voices are
            // ready in the frame in which the stolen slot becomes free. The stream was played first.
            worker.release();
            for (u32 frame = 0; frame < 4; ++frame) {
                jobs.wait_idle();
                testing::step_frames(engine, 1);
            }

            CHECK(engine.voice(stealer.value())->state == voice_state::PLAYING);
            CHECK(engine.voice(stream.value())->state == voice_state::PLAYING);
            CHECK(engine.stats().activeVoices == MAX_VOICES);
            CHECK(engine.stats().underruns == 0);
        }
        jobs.stop();
    }

    TEST_CASE("regression - code sweep F024 a streamed voice keeps the mixer slot it found while it was loading") {
        testing::log_capture logs = {};
        core::jobs::job_system jobs = {};
        core::jobs::job_system_desc desc = {};
        desc.workerCount = 1;
        CONJURE_REQUIRE_OK(jobs.start(desc));
        {
            audio_settings settings = testing::null_settings();
            settings.jobs = &jobs;
            audio_engine engine(settings);

            // The stream is played into an empty mixer; MAX_VOICES looping voices are played while its first
            // chunk is still queued. It holds one of the slots, so the last of them has to steal.
            held_worker worker(jobs);
            const core::result<voice_id> stream = engine.play(streamed_clip(0.5), retained(true));
            CONJURE_REQUIRE_OK(stream);
            fill_mixer_with_stealable_voices(engine);
            REQUIRE(engine.voice(stream.value())->state == voice_state::PRIMING);
            CHECK(engine.active_voice_count() == MAX_VOICES);

            worker.release();
            for (u32 frame = 0; frame < 4; ++frame) {
                jobs.wait_idle();
                testing::step_frames(engine, 1);
            }

            CHECK(engine.voice(stream.value())->state == voice_state::PLAYING);
            CHECK(engine.stats().activeVoices == MAX_VOICES);
            CHECK(engine.stats().underruns == 0);
        }
        jobs.stop();
    }

    TEST_CASE("audio_engine - a voice that ends before it starts gives the slot it waited for back") {
        testing::log_capture logs = {};
        const std::shared_ptr<const pcm_buffer> tone = testing::make_sine_pcm(440.0, 2.0, 0.01f);

        SUBCASE("a stream stopped while its first chunk is queued") {
            core::jobs::job_system jobs = {};
            core::jobs::job_system_desc desc = {};
            desc.workerCount = 1;
            CONJURE_REQUIRE_OK(jobs.start(desc));
            {
                audio_settings settings = testing::null_settings();
                settings.jobs = &jobs;
                audio_engine engine(settings);
                held_worker worker(jobs);
                const core::result<voice_id> stream = engine.play(streamed_clip(0.5), retained(true));
                CONJURE_REQUIRE_OK(stream);
                engine.stop(stream.value());
                REQUIRE(engine.voice(stream.value())->state == voice_state::STOPPED);

                // Every one of the MAX_VOICES voices finds a slot of its own: none has to steal.
                fill_mixer_with_stealable_voices(engine);
                testing::step_frames(engine, 1);
                CHECK(engine.stats().activeVoices == MAX_VOICES);
                CHECK(engine.stats().voicesDropped == 0);
            }
            jobs.stop();
        }

        SUBCASE("a voice stopped while the voice it stole from fades out") {
            audio_engine engine(testing::null_settings());
            fill_mixer_with_stealable_voices(engine);
            play_params important = retained(true);
            important.priority = 200;
            const core::result<voice_id> stealer = engine.play(tone, important);
            CONJURE_REQUIRE_OK(stealer);
            REQUIRE(engine.voice(stealer.value())->state == voice_state::PRIMING);
            engine.stop(stealer.value());
            testing::step_frames(engine, 1);   // the stolen voice ends; nothing waits for its slot any more

            // The next voice takes that slot at once instead of stealing a second one.
            const core::result<voice_id> next = engine.play(tone, retained(true));
            CONJURE_REQUIRE_OK(next);
            CHECK(engine.voice(next.value())->state == voice_state::PLAYING);
            testing::step_frames(engine, 1);
            CHECK(engine.stats().activeVoices == MAX_VOICES);
        }
    }
}
