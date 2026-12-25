#include "conjure/testing/doctest.h"

#include "wav_builder.h"

#include "audio/stream_slot.h"
#include "conjure/audio/audio_types.h"

#include "conjure/core/jobs/job_system.h"

#include <array>
#include <memory>
#include <vector>

using namespace conjure;
using namespace conjure::audio;

TEST_SUITE("audio/stream_slot") {

    TEST_CASE("stream_slot - a queued seek owns the decoder until its last write") {
        testing::wav_spec spec = {};
        spec.channels = 2;
        audio::detail::stream_slot stream = {};
        stream.encoded = std::make_shared<const std::vector<byte>>(testing::build_wav(spec));
        stream.channels = spec.channels;
        stream.ring.reset(stream.channels);
        CONJURE_REQUIRE_OK(stream.decoder.open(*stream.encoded));
        stream.seekTarget = 723;
        stream.seekRequested = stream.seekTarget;
        stream.seekPending = true;

        core::jobs::job_system jobs = {};
        core::jobs::job_system_desc desc = {};
        desc.workerCount = 1;
        CONJURE_REQUIRE_OK(jobs.start(desc));
        REQUIRE(stream.idle());
        REQUIRE(stream.try_begin_job());
        CHECK_FALSE(stream.idle());
        CHECK_FALSE(stream.try_begin_job());

        stream.job = jobs.schedule([&stream]() {
            stream.run_decode_job();
        });
        jobs.wait(stream.job);
        jobs.stop();
        REQUIRE(stream.idle());
        CHECK_FALSE(stream.seekPending);
        CHECK(stream.decoderStart == 723);
        CHECK(stream.ring.available_frames() == STREAM_RING_FRAMES);
        CHECK(stream.decoder.position() == 723 + STREAM_RING_FRAMES);

        // The next user may reset both sides only after the reader and the job have left.
        stream.ring.reset(stream.channels);
        REQUIRE(stream.try_begin_job());
        stream.run_decode_job();
        REQUIRE(stream.idle());
        CHECK(stream.decoder.position() == 723 + 2 * STREAM_RING_FRAMES);
    }

    TEST_CASE("stream_slot - live priming waits for the job and a pending handover can be cancelled") {
        testing::wav_spec spec = {};
        audio::detail::stream_slot stream = {};
        stream.encoded = std::make_shared<const std::vector<byte>>(testing::build_wav(spec));
        CONJURE_REQUIRE_OK(stream.decoder.open(*stream.encoded));
        REQUIRE(stream.try_begin_job());
        // A null device can play from the first chunk. Its refill job may still own the decoder
        // when a real device takes over. Neither device needs to wait here on the main thread.
        const std::array<f32, STREAM_CHUNK_FRAMES> chunk = {};
        REQUIRE(stream.ring.push_frames(chunk) == STREAM_CHUNK_FRAMES);
        CHECK(stream.primed(false));
        CHECK_FALSE(stream.primed(true));
        stream.register_refills();
        CHECK_FALSE(stream.try_begin_refill());
        stream.withdraw_refills();
        CHECK_FALSE(stream.idle());
        stream.run_decode_job();
        CHECK(stream.idle());
        CHECK(stream.primed(true));
        CHECK_FALSE(stream.try_begin_refill());

        // Leave the next transfer pending until the null job publishes its last write.
        REQUIRE(stream.try_begin_job());
        stream.register_refills();
        stream.run_decode_job();
        CHECK_FALSE(stream.idle());
        REQUIRE(stream.try_begin_refill());
        CHECK_FALSE(stream.try_begin_job());
        CHECK_FALSE(stream.refill_chunk());
        stream.withdraw_refills();
        CHECK(stream.idle());
    }

    TEST_CASE("stream_slot - seek and reuse wait for a claimed live chunk to return") {
        testing::wav_spec spec = {};
        audio::detail::stream_slot stream = {};
        stream.encoded = std::make_shared<const std::vector<byte>>(testing::build_wav(spec));
        CONJURE_REQUIRE_OK(stream.decoder.open(*stream.encoded));
        stream.register_refills();
        CHECK_FALSE(stream.try_begin_job());
        REQUIRE(stream.try_begin_refill());
        stream.withdraw_refills();
        CHECK_FALSE(stream.idle());
        CHECK_FALSE(stream.try_begin_job());
        CHECK_FALSE(stream.try_begin_refill());
        static_cast<void>(stream.refill_chunk());
        REQUIRE(stream.idle());
        CHECK(stream.ring.available_frames() == STREAM_CHUNK_FRAMES);
        stream.ring.reset(1);
        stream.seekTarget = 17000;
        stream.seekRequested = stream.seekTarget;
        stream.seekPending = true;
        REQUIRE(stream.try_begin_job());
        stream.run_decode_job();
        CHECK(stream.decoderStart == 17000);
        CHECK(stream.decoder.position() == 17000 + STREAM_RING_FRAMES);
        CHECK_FALSE(stream.try_begin_refill());
    }
}
