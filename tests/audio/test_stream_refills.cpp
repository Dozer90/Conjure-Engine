#include "conjure/testing/doctest.h"

#include "wav_builder.h"

#include "audio/commands.h"
#include "audio/device_restart.h"
#include "audio/mixer.h"
#include "audio/stream_refills.h"
#include "audio/stream_slot.h"
#include "conjure/audio/audio_types.h"
#include "conjure/audio/null_backend.h"

#include "conjure/core/clock.h"
#include "conjure/core/jobs/job_system.h"

#include <algorithm>
#include <array>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <semaphore>
#include <vector>

using namespace conjure;
using namespace conjure::audio;

namespace {
    constexpr u32 PERIOD = 192;
    constexpr u32 PERIODS = 500;
    constexpr u32 FRAMES = PERIOD * PERIODS;

    // A manual clock has a plain double. The virtual device advances it only while the worker is
    // parked. A fired deadline waits for the next park, outside the mixer callback in both directions.
    class virtual_alarm {
        private:
            std::mutex mGate = {};
            std::condition_variable mChanged = {};
            core::manual_clock mClock = {};
            f64 mDeadline = 0.0;
            u32 mInterval = 0;
            bool mParked = false;
            bool mPending = false;

        public:
            void notify() {
                const std::lock_guard lock(mGate);
                mPending = true;
                mChanged.notify_all();
            }

            void wait(u32 milliseconds) {
                std::unique_lock lock(mGate);
                mInterval = milliseconds;
                // Allow the full 16 ms a nominal 10 ms wait can take on a coarse timer.
                mDeadline = mClock.now_seconds() + static_cast<f64>(std::max(16u, milliseconds)) / 1000.0;
                mParked = true;
                mChanged.notify_all();
                mChanged.wait(lock, [this]() {
                    return mPending;
                });
                mPending = false;
                mParked = false;
            }

            [[nodiscard]] u32 advance(f64 seconds) {
                std::unique_lock lock(mGate);
                const auto parked = [this]() {
                    return mParked && !mPending;
                };
                mChanged.wait(lock, parked);
                mClock.advance(seconds);
                // Four 4 ms advances and a single 16 ms addition can round in opposite directions.
                if (mInterval != 0 && mClock.now_seconds() + 1.0e-12 >= mDeadline) {
                    mPending = true;
                    mChanged.notify_all();
                    mChanged.wait(lock, parked);
                }
                return mInterval;
            }
    };

    // Release the pool even if a REQUIRE unwinds the test.
    class busy_pool {
        private:
            core::jobs::job_system &mJobs;
            std::binary_semaphore mEntered{0};
            std::binary_semaphore mRelease{0};
            core::jobs::job_handle mJob = {};

        public:
            explicit busy_pool(core::jobs::job_system &jobs) :
                mJobs(jobs) {
                REQUIRE(jobs.worker_count() == 1);
                mJob = jobs.schedule([this]() {
                    mEntered.release();
                    mRelease.acquire();
                });
                mEntered.acquire();
            }

            ~busy_pool() {
                mRelease.release();
                mJobs.wait(mJob);
            }
    };

    void play_stream(mixer &mix, audio::detail::stream_slot &stream, u32 index, bool loop) {
        voice_command command = {};
        command.voiceIndex = index;
        command.generation = 1;
        command.payload.play = play_payload{};
        command.payload.play.stream = &stream.ring;
        command.payload.play.channels = stream.channels;
        command.payload.play.clipFrames = stream.clipFrames;
        command.payload.play.loop = loop;
        command.payload.play.gain = 0.0f;
        REQUIRE(mix.commands().try_push(command));
        command.kind = command_kind::SET_GAIN;
        command.payload.scalar = 0.05f;
        command.fadeFrames = 240;
        REQUIRE(mix.commands().try_push(command));
    }

    // The null device supplies deterministic callbacks to the production mixer. Only the reference
    // advances the game loop's decoder jobs. During a stall the device and the live producer run alone.
    std::vector<f32> render_music(u32 count, bool stall, bool restart, u32 clipFrames) {
        const bool loop = clipFrames < FRAMES;
        testing::wav_spec spec = {};
        spec.channels = 2;
        spec.frameCount = clipFrames;
        const auto encoded = std::make_shared<const std::vector<byte>>(testing::build_wav(spec));
        core::jobs::job_system jobs = {};
        core::jobs::job_system_desc desc = {};
        desc.workerCount = 1;
        CONJURE_REQUIRE_OK(jobs.start(desc));
        std::vector<audio::detail::stream_slot> streams(count);
        auto mix = std::make_unique<mixer>(48000);
        null_backend device = {};
        backend_desc output = {};
        output.callback = &mixer::render_callback;
        output.user = mix.get();
        output.periodFrames = PERIOD;
        CONJURE_REQUIRE_OK(device.start(output));
        device.set_capture_frames(FRAMES);
        for (auto &stream : streams) {
            stream.encoded = encoded;
            stream.channels = spec.channels;
            stream.clipFrames = spec.frameCount;
            stream.loop.store(loop);
            stream.ring.reset(stream.channels);
            CONJURE_REQUIRE_OK(stream.decoder.open(*encoded));
            REQUIRE(stream.try_begin_job());
            stream.job = jobs.schedule([&stream]() {
                stream.run_decode_job();
            });
            jobs.wait(stream.job);
            REQUIRE(stream.primed(stall));
        }
        if (stall) {
            busy_pool occupied(jobs);
            virtual_alarm alarm = {};
            audio::detail::stream_refills<virtual_alarm> service(streams, alarm);
            CHECK(alarm.advance(0.0) == 0);   // no stream registered
            for (u32 index = 0; index < count; ++index) {
                service.attach(streams[index]);
                play_stream(*mix, streams[index], index, loop);
            }
            REQUIRE(alarm.advance(0.0) == 10);
            for (u32 period = 0; period < PERIODS; ++period) {
                if (restart && period == PERIODS / 2) {
                    // Stop and reopen the same output with the game loop still parked. No new PLAY.
                    CHECK(mix->slot_cursor(0) == FRAMES / 2);
                    device.simulate_device_loss();
                    CONJURE_REQUIRE_OK(audio::detail::restart_output(device, output, mix.get()));
                    CHECK(device.stats().framesRendered == 0);
                }
                device.render_frames(PERIOD);
                static_cast<void>(alarm.advance(0.004));
            }
            if (restart) {
                CHECK(device.stats().framesRendered == FRAMES / 2);
            }
            device.stop();
            service.detach(streams.front());
            if (count == 1) {
                CHECK(alarm.advance(0.0) == 0);
            }
        } else {
            for (u32 index = 0; index < count; ++index) {
                play_stream(*mix, streams[index], index, loop);
            }
            for (u32 period = 0; period < PERIODS; ++period) {
                device.render_frames(PERIOD);
                for (auto &stream : streams) {
                    if (stream.ring.free_frames() >= STREAM_CHUNK_FRAMES) {
                        REQUIRE(stream.try_begin_job());
                        stream.run_decode_job();
                    }
                }
            }
            device.stop();
        }
        jobs.stop();
        CHECK(mix->underruns() == 0);
        CHECK(mix->frames_rendered() == FRAMES);
        for (u32 index = 0; index < count; ++index) {
            CAPTURE(index);
            CHECK(mix->slot_cursor(index) == FRAMES % clipFrames);
            CHECK(streams[index].idle());
        }
        REQUIRE(device.captured().size() == FRAMES * MIX_CHANNELS);
        return std::vector<f32>(device.captured().begin(), device.captured().end());
    }

    void check_music(u32 count, bool restart, u32 clipFrames = 144000) {
        const auto reference = render_music(count, false, false, clipFrames);
        REQUIRE(testing::peak_of(reference) > 0.01f);
        REQUIRE(testing::peak_of(reference) < 1.0f);
        const auto stalled = render_music(count, true, restart, clipFrames);
        CHECK(std::equal(stalled.begin(), stalled.end(), reference.begin(), reference.end()));
    }
}

TEST_SUITE("audio/stream_refills") {
    TEST_CASE("regression - #368 streamed music plays through two seconds without the game loop or job pool") {
        SUBCASE("one stream") {
            check_music(1, false);
        }
        SUBCASE("ten streams") {
            check_music(10, false);
        }
        SUBCASE("short loop returns partial chunks") {
            check_music(1, false, 127);
        }
    }

    TEST_CASE("regression - #368 music continues when the device restarts during a main loop stall") {
        check_music(1, true);
    }

    TEST_CASE("stream_refills - live shutdown returns the writer before slot reuse") {
        testing::wav_spec spec = {};
        spec.frameCount = 127;
        std::array<audio::detail::stream_slot, 1> streams = {};
        auto &stream = streams.front();
        stream.encoded = std::make_shared<const std::vector<byte>>(testing::build_wav(spec));
        audio::detail::refill_alarm alarm = {};
        for (u32 cycle = 0; cycle < 8; ++cycle) {
            CAPTURE(cycle);
            REQUIRE(stream.idle());
            stream.ring.reset(1);
            CONJURE_REQUIRE_OK(stream.decoder.open(*stream.encoded));
            stream.loop.store(true);
            {
                audio::detail::stream_refills<audio::detail::refill_alarm> service(streams, alarm);
                service.attach(stream);
                stream.loop.store(false);
                if (cycle % 2 == 0) {
                    service.detach(stream);
                }
            }
            REQUIRE(stream.idle());
            stream.decoder.close();
        }
    }
}
