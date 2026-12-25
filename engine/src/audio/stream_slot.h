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
    /// One of the MAX_STREAMING_VOICES decode pipelines. The mixer only reads the ring. A job or
    /// the live refill thread writes it, never both. Only the main thread opens or closes the decoder.
    /// </summary>
    struct stream_slot {
        stream_ring ring{STREAM_RING_FRAMES};
        std::shared_ptr<const std::vector<byte>> encoded = nullptr;   // outlives the decoder
        streaming_decoder decoder = {};
        std::vector<f32> scratch = std::vector<f32>(static_cast<usize>(STREAM_CHUNK_FRAMES) * MIX_CHANNELS, 0.0f);
        std::atomic<bool> loop = false;
        core::jobs::job_handle job = {};
        bool inUse = false;
        bool releasing = false;              // freed once the writer has returned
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
            // One word so registration cannot lose a concurrent job completion or withdrawal lose
            // a claim. Zero belongs to the main thread. JOB and FILLING are mutually exclusive.
            // LIVE alone means ready. JOB | LIVE lets an existing null job finish during handover.
            // Clearing LIVE during a visit leaves FILLING until the worker's last decoder access.
            static constexpr u8 JOB = 1;
            static constexpr u8 LIVE = 2;
            static constexpr u8 FILLING = 4;
            std::atomic<u8> mWriter = 0;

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

            /// <summary>
            /// A null device can start once one chunk is available. Live playback needs the whole
            /// priming job to have returned before handing the decoder to the refill thread.
            /// </summary>
            [[nodiscard]] bool primed(bool live) const noexcept;

            /// <summary>
            /// Publish the slot for live playback. Any remaining stand-in job finishes first.
            /// </summary>
            void register_refills() noexcept;

            /// <summary>
            /// Prevent further claims. An existing claim must still return before reset or reuse.
            /// </summary>
            void withdraw_refills() noexcept;

            /// <summary>
            /// True for slots that need periodic attention, even during a device handover.
            /// </summary>
            [[nodiscard]] bool registered() const noexcept;

            /// <summary>
            /// Claim one visit if the slot is registered and no job is using it.
            /// </summary>
            [[nodiscard]] bool try_begin_refill() noexcept;

            /// <summary>
            /// Decode at most one chunk, return the claim and report whether another chunk fits.
            /// </summary>
            [[nodiscard]] bool refill_chunk() noexcept;

        private:
            [[nodiscard]] u32 decode_chunk() noexcept;
    };
}
