#pragma once

#include "audio/stream_ring.h"
#include "conjure/audio/audio_types.h"
#include "conjure/audio/decoder.h"

#include "conjure/core/jobs/job_handle.h"
#include "conjure/core/types.h"

#include <atomic>
#include <limits>
#include <memory>
#include <vector>

namespace conjure::audio::detail {
    /// <summary>
    /// One of the MAX_STREAMING_VOICES decode pipelines: the ring the mixer reads, the decoder a job
    /// drives, and the flags that make "one producer at a time" true.
    /// </summary>
    struct stream_slot {
        stream_ring ring{STREAM_RING_FRAMES};
        std::shared_ptr<const std::vector<byte>> encoded = nullptr;   // outlives the decoder
        streaming_decoder decoder = {};
        std::vector<f32> scratch = std::vector<f32>(static_cast<usize>(STREAM_CHUNK_FRAMES) * MIX_CHANNELS, 0.0f);
        std::atomic<bool> loop = false;
        core::jobs::job_handle job = {};
        bool inUse = false;
        bool releasing = false;              // freed once the job in flight has finished
        u32 ownerEntry = std::numeric_limits<u32>::max();
        u64 clipFrames = 0;
        u16 channels = 1;
        // A seek the main thread hands to a decode job as it starts the job, and where the decoder stood after
        // it. The main thread reads the result after acquiring the slot from the job.
        bool seekPending = false;
        bool seekAtStart = false;            // the start offset of play(), which warns in other words than seek()
        u64 seekTarget = 0;
        u64 seekRequested = 0;               // the frame the caller named, for the warning
        u64 decoderStart = 0;

        private:
            enum class writer : u8 {
                MAIN,
                JOB
            };

            std::atomic<writer> mWriter = writer::MAIN;

        public:
            /// <summary>
            /// True when the main thread owns the decoder. Reset also needs an idle reader.
            /// </summary>
            [[nodiscard]] bool idle() const noexcept;

            /// <summary>
            /// Reserve the slot before dispatch so even a queued job excludes a second writer.
            /// </summary>
            [[nodiscard]] bool try_begin_job() noexcept;

            /// <summary>
            /// Seek if requested, then fill up to one ring and return ownership.
            /// </summary>
            void run_decode_job() noexcept;

        private:
            [[nodiscard]] u32 decode_chunk() noexcept;
    };
}
