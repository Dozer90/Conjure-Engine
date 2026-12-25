#include "audio/stream_slot.h"
#include "conjure/audio/log_category.h"

#include "conjure/core/log.h"

#include <atomic>
#include <span>

using namespace conjure;
using namespace conjure::audio;
using namespace conjure::audio::detail;

bool stream_slot::idle() const noexcept {
    return mWriter.load(std::memory_order_acquire) == 0;
}

bool stream_slot::try_begin_job() noexcept {
    u8 expected = 0;
    return mWriter.compare_exchange_strong(expected, JOB, std::memory_order_acq_rel);
}

bool stream_slot::primed(bool live) const noexcept {
    return (!live || idle()) && (ring.available_frames() >= STREAM_CHUNK_FRAMES || ring.end_of_stream());
}

void stream_slot::register_refills() noexcept {
    mWriter.fetch_or(LIVE, std::memory_order_acq_rel);
}

void stream_slot::withdraw_refills() noexcept {
    mWriter.fetch_and(static_cast<u8>(~LIVE), std::memory_order_acq_rel);
}

bool stream_slot::registered() const noexcept {
    return (mWriter.load(std::memory_order_acquire) & LIVE) != 0;
}

bool stream_slot::try_begin_refill() noexcept {
    u8 expected = LIVE;
    return mWriter.compare_exchange_strong(expected, LIVE | FILLING, std::memory_order_acq_rel);
}

bool stream_slot::refill_chunk() noexcept {
    bool again = false;
    if (!ring.end_of_stream() && ring.free_frames() >= STREAM_CHUNK_FRAMES) {
        // A short loop may produce less than one chunk. Give every other stream a turn before
        // trying again, even when there is room for much more.
        again = decode_chunk() != 0 && ring.free_frames() >= STREAM_CHUNK_FRAMES;
    }
    mWriter.fetch_and(static_cast<u8>(~FILLING), std::memory_order_release);
    return again;
}

/// <summary>
/// Decodes one chunk into the ring (loop-aware) and returns its frames; a read that yields nothing ends the
/// stream.
/// </summary>
u32 stream_slot::decode_chunk() noexcept {
    const usize chunkSamples = static_cast<usize>(STREAM_CHUNK_FRAMES) * channels;
    std::span<f32> samples(scratch.data(), chunkSamples);

    usize frames = decoder.read(samples);
    if (frames < STREAM_CHUNK_FRAMES && loop.load(std::memory_order_acquire)) {
        if (decoder.seek(0).has_value()) {
            const std::span<f32> remainder = samples.subspan(frames * channels);
            frames += decoder.read(remainder);
        }
    }
    if (frames == 0) {
        // Either the stream ended (no loop) or the decoder cannot produce more: the voice ends.
        ring.set_end_of_stream(true);
    }
    ring.push_frames(samples.first(frames * channels));
    return static_cast<u32>(frames);
}

/// <summary>
/// The decode job (docs/design/12_audio.md 3.7). It first seeks the decoder when the main thread asked for
/// that: a seek in a compressed stream decodes its way to the target (an MP3 every frame on the way, and
/// from the start of the file when the target lies behind), which is no work for a game frame. Then it
/// decodes chunks until the ring has no room for another, the stream ends, or one ring length is done. One
/// chunk per job starved every voice that reads more than a chunk per update: any voice below 12 updates a
/// second, and one at pitch 4 below 47 (code sweep F324).
/// </summary>
void stream_slot::run_decode_job() noexcept {
    if (seekPending) {
        if (!decoder.seek(seekTarget).has_value()) {
            if (seekAtStart) {
                CONJURE_LOG_WARN(
                  LOG_AUDIO,
                  "streamed voice could not seek to its start; playing from the beginning"
                );
            } else {
                CONJURE_LOG_WARN(
                  LOG_AUDIO,
                  "streamed voice seek to frame {} failed; continuing from frame {}",
                  seekRequested,
                  decoder.position()
                );
            }
        }
        // Where the next decoded chunk starts, whether or not the seek landed: the frame the voice starts or
        // resumes at, and the cursor it reports, must match the audio.
        decoderStart = decoder.position();
        seekPending = false;
    }
    // The frame bound only matters while the mixer pops as fast as this decodes; otherwise the ring is full,
    // or the stream at its end, well before it.
    u32 decoded = 0;
    while (decoded < STREAM_RING_FRAMES && !ring.end_of_stream() && ring.free_frames() >= STREAM_CHUNK_FRAMES) {
        decoded += decode_chunk();
    }
    mWriter.fetch_and(static_cast<u8>(~JOB), std::memory_order_release);
}
