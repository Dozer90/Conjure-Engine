#include "conjure/testing/doctest.h"

#include "wav_builder.h"

#include "audio/stream_slot.h"
#include "conjure/audio/audio_types.h"

#include "conjure/core/jobs/job_system.h"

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
}
