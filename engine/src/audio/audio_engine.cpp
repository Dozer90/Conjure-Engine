#include "conjure/audio/audio_engine.h"
#include "audio/audio_engine_factory.h"
#include "audio/commands.h"
#include "audio/device_restart.h"
#include "audio/group_table.h"
#include "audio/mixer.h"
#include "audio/stream_refills.h"
#include "audio/stream_slot.h"
#include "conjure/audio/audio_error.h"
#include "conjure/audio/decoder.h"
#include "conjure/audio/log_category.h"

#include "conjure/core/assert.h"
#include "conjure/core/containers/flat_hash_map.h"
#include "conjure/core/error.h"
#include "conjure/core/jobs/main_thread.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <limits>
#include <optional>
#include <span>
#include <thread>
#include <type_traits>
#include <utility>

using namespace conjure;
using namespace conjure::audio;

/*===========================================================================*/
/*===========================================================================*/
// Private types

namespace conjure::audio::detail {
    // Voice entries outnumber mixer slots so a voice waiting for a stolen slot has an id of its own.
    constexpr u32 VOICE_TABLE_CAPACITY = MAX_VOICES * 2;
    constexpr u32 INVALID_INDEX = std::numeric_limits<u32>::max();
    constexpr f32 GAIN_EPSILON = 1.0e-4f;
    constexpr f32 PAN_EPSILON = 1.0e-3f;
    constexpr f64 STEP_EPSILON = 1.0e-3;

    /// <summary>
    /// Where a streamed voice is in a seek: PAUSE sent and awaiting the acknowledgement, the ring
    /// reset pending (no writer may be in flight), the decode job that seeks the decoder
    /// awaited, or the primed chunk awaited.
    /// </summary>
    enum class seek_phase : u8 {
        NONE,
        WAIT_PAUSE,
        WAIT_RESET,
        WAIT_SEEK,
        WAIT_PRIME
    };

    /// <summary>
    /// Main-thread record of one voice.
    /// </summary>
    struct voice_slot {
        voice_info info = {};
        std::shared_ptr<const pcm_buffer> pcm = nullptr;
        stream_slot *stream = nullptr;
        play_params params = {};
        attenuation_params attenuation = {};
        math::vec3 position = math::vec3(0.0f);
        math::vec3 velocity = math::vec3(0.0f);
        bool hasPosition = false;
        u32 mixerIndex = INVALID_INDEX;
        u32 mixerGeneration = 0;
        bool hasMixerSlot = false;           // PLAY sent; the slot is owned until the mixer acknowledges the end
        bool awaitingSlot = false;           // holds the reservation of slot mixerIndex and starts there
        bool releaseRequested = false;
        bool stolen = false;
        bool reported = false;               // appeared in finished_voices()
        bool userPaused = false;
        seek_phase seekPhase = seek_phase::NONE;
        u64 seekFrame = 0;
        u32 seeksSent = 0;                   // SEEKs pushed to the current mixer occupant (mixer_voice::seeksApplied)
        u32 resumesSent = 0;                 // RESUMEs pushed to this occupant (mixer_voice::resumesApplied)
        f32 lastGain = -1.0f;
        f32 lastPan = 0.0f;
        f64 lastStep = 0.0;
        f32 attenuationGain = 1.0f;
        f32 pitchRatio = 1.0f;
        u32 clipRate = 48000;
        u64 clipFrames = 0;
        u64 streamStartFrame = 0;            // where the streamed voice's decoder stands for its PLAY
        u16 channels = 1;
    };

    /// <summary>
    /// What audio_engine::voice() reads from any thread: a copy of the main-thread mirror taken
    /// at the end of play() and of every update(), published through a per-entry seqlock.
    /// </summary>
    struct voice_mirror {
        voice_info info = {};
        u32 mixerIndex = INVALID_INDEX;
        u32 mixerGeneration = 0;
        u32 seeksSent = 0;
        bool hasMixerSlot = false;
    };

    // The seqlock payload is the mirror's object representation in relaxed atomic words: a reader that races the
    // writer copies atomics, never a plain struct the main thread is writing (code sweep F580). Its padding
    // bytes travel too, which is harmless for a trivially copyable type.
    static_assert(std::is_trivially_copyable_v<voice_mirror>, "the voice mirror travels as raw words");
    constexpr usize MIRROR_WORDS = (sizeof(voice_mirror) + sizeof(u64) - 1) / sizeof(u64);
    using mirror_words = std::array<u64, MIRROR_WORDS>;

    // While a null backend stands in, the device is tried this often: frame time from the end of the last try. No
    // setting, because nothing a game could choose here would be better for the person who waits for the sound.
    constexpr f32 DEVICE_SEARCH_SECONDS = 5.0f;

    // Reads that find the writer mid-publish spin this many times before they start yielding the thread.
    constexpr u32 MIRROR_SPIN_ATTEMPTS = 64;

    struct voice_entry {
        std::atomic<u32> generation = 0;
        std::atomic<u8> state = static_cast<u8>(voice_state::FREE);
        bool live = false;
        u32 nextFree = INVALID_INDEX;
        voice_slot slot = {};
        std::atomic<u32> mirrorSequence = 0;   // seqlock of 'mirror': odd while the main thread writes it
        std::array<std::atomic<u64>, MIRROR_WORDS> mirror = {};
    };

    struct source_fade {
        assets::asset_id clip = {};
        voice_id voice = {};
        u64 first = 0;
        f64 duration = 0.0;
        f32 start = 0.0f;
        f32 target = 0.0f;
        f32 last = 0.0f;
    };

    [[nodiscard]] u32 seconds_to_frames(f32 seconds, u32 sampleRate) noexcept {
        if (!(seconds > 0.0f)) {
            return 1;
        }
        const f64 frames = std::round(static_cast<f64>(seconds) * static_cast<f64>(sampleRate));
        return static_cast<u32>(std::clamp(frames, 1.0, static_cast<f64>(std::numeric_limits<u32>::max())));
    }
}

using namespace conjure::audio::detail;

struct audio_engine::state {
    audio_settings settings = {};
    std::unique_ptr<audio_backend> device = nullptr;      // the requested backend, kept for the engine's whole life
    std::unique_ptr<null_backend> standIn = nullptr;      // renders in silence while the device does not open
    null_backend *nullBackend = nullptr;                  // the one of the two that renders, when it is a null one
    std::optional<core::error> backendError = std::nullopt;
    backend_desc desc = {};                               // of 'device'; the stand-in gets the mixer itself
    std::atomic<bool> deviceMixes = false;                // the device's callback runs the mixer (device_callback)
    mixer mix{48000};
    std::array<voice_entry, VOICE_TABLE_CAPACITY> voices = {};
    u32 freeHead = INVALID_INDEX;
    u32 liveVoices = 0;
    std::array<u32, MAX_VOICES> slotOwner = {};           // voice entry owning each mixer slot
    std::array<u32, MAX_VOICES> slotReserved = {};        // voice entry that starts on each mixer slot next
    std::array<u32, MAX_VOICES> slotGeneration = {};      // last generation issued per mixer slot
    std::array<stream_slot, MAX_STREAMING_VOICES> streams = {};
    refill_alarm refillAlarm = {};
    std::optional<stream_refills<refill_alarm>> refills = std::nullopt;
    group_table groups = {};
    core::flat_hash_map<u64, source_fade> fades = {};
    listener_state listener = {};
    std::vector<voice_command> spill = {};
    usize spillHead = 0;
    std::vector<voice_id> finished = {};
    std::vector<voice_id> finishedPublished = {};
    bool masterPaused = false;
    bool recovering = false;                              // LOST observed; retries driven by the engine
    f32 recoveryTimer = 0.0f;
    u32 recoveryAttempts = 0;
    f32 changeQuietSeconds = 0.0f;                        // until a changed output may be logged again
    f32 searchTimer = 0.0f;                               // since the last try to open the device, with a stand-in
    bool restartPending = false;                          // a restart was begun; its result is not taken yet
    core::jobs::job_handle restartJob = {};
    std::optional<core::error> restartError = std::nullopt;   // its failure, set before restartInFlight clears
    std::atomic<bool> restartInFlight = false;            // the restart runs, and it alone uses the device
    std::atomic<bool> restartCancelled = false;           // a queued restart opens nothing: its result is not wanted
    u32 activeVoices = 0;                                 // live voices that have not ended
    std::atomic<u32> voicesDropped = 0;
    std::atomic<u32> peakVoices = 0;
    std::atomic<u32> streamingVoices = 0;
    std::atomic<u64> commandsSent = 0;
    std::atomic<u64> commandsSpilled = 0;
    std::atomic<u64> eventsReceived = 0;
    std::atomic<u32> deviceRestarts = 0;
    std::atomic<bool> fellBackToNull = false;
    std::atomic<u8> deviceStateMirror = static_cast<u8>(device_state::STOPPED);
};

/*===========================================================================*/
/*===========================================================================*/
// Private helpers

struct conjure::audio::detail::audio_engine_helpers {
    using engine_state = audio_engine::state;

    /*-----------------------------------------------------------------------*/
    // Commands

    static void push_command(engine_state &state, const voice_command &command) {
        state.commandsSent.fetch_add(1, std::memory_order_relaxed);
        if (state.spillHead < state.spill.size() || !state.mix.commands().try_push(command)) {
            state.spill.push_back(command);
            state.commandsSpilled.fetch_add(1, std::memory_order_relaxed);
        }
    }

    static void flush_spill(engine_state &state) {
        while (state.spillHead < state.spill.size()) {
            if (!state.mix.commands().try_push(state.spill[state.spillHead])) {
                break;
            }
            ++state.spillHead;
        }
        if (state.spillHead >= state.spill.size()) {
            state.spill.clear();
            state.spillHead = 0;
        }
    }

    /// <summary>
    /// Tells the mixer the effective gain of a group slot. With 'ramped' the voices that are playing in the
    /// group reach it over DEFAULT_RAMP_SECONDS, as a voice's own gain does (code sweep F320); a group nothing
    /// plays in takes it at once either way. Without it the gain applies at once: a new group must not start
    /// from the gain the last occupant of its slot had.
    /// </summary>
    static void push_group_gain(engine_state &state, u8 groupIndex, bool ramped) {
        voice_command command = {};
        command.kind = command_kind::SET_GROUP_GAIN;
        command.groupIndex = groupIndex;
        command.fadeFrames = ramped ? seconds_to_frames(DEFAULT_RAMP_SECONDS, state.mix.sample_rate()) : 0;
        command.payload.scalar = state.groups.effective_gain(groupIndex);
        push_command(state, command);
    }

    /// <summary>
    /// Tells the mixer the effective paused flag of a group slot: the group's own flag or any
    /// ancestor's (A17), false for a free slot.
    /// </summary>
    static void push_group_paused(engine_state &state, u8 groupIndex, bool moreGroupPauses = false) {
        voice_command command = {};
        command.kind = command_kind::SET_GROUP_PAUSED;
        command.groupIndex = groupIndex;
        command.moreGroupPauses = moreGroupPauses;
        command.fadeFrames = seconds_to_frames(DEFAULT_RAMP_SECONDS, state.mix.sample_rate());
        command.payload.flag = state.groups.effective_paused(groupIndex);
        push_command(state, command);
    }

    [[nodiscard]] static voice_command voice_message(const voice_slot &slot, command_kind kind) noexcept {
        voice_command command = {};
        command.kind = kind;
        command.voiceIndex = slot.mixerIndex;
        command.generation = slot.mixerGeneration;
        return command;
    }

    static void push_resume(engine_state &state, voice_slot &slot, bool afterSeek) {
        voice_command command = voice_message(slot, command_kind::RESUME);
        command.fadeFrames = seconds_to_frames(DEFAULT_RAMP_SECONDS, state.mix.sample_rate());
        command.afterSeek = afterSeek;
        push_command(state, command);
        ++slot.resumesSent;
    }

    /// <summary>
    /// Sends SEEK to the voice's mixer occupant, records the target as the reported cursor and
    /// publishes the mirror. The count lets readers tell when the mixer's published cursor has caught
    /// up (seek_landed). The mirror goes out here, before any later state change: voice() loads the
    /// state (acquire) before the snapshot, so a reader that sees a state stored after this call
    /// (PLAYING on the RESUME that follows a streamed seek) also sees this count and target, and
    /// never pairs that state with the pre-seek count, which the mixer has already caught up with.
    /// </summary>
    static void push_seek(engine_state &state, voice_entry &entry, u64 frame) {
        voice_slot &slot = entry.slot;
        voice_command command = voice_message(slot, command_kind::SEEK);
        command.payload.frame = frame;
        push_command(state, command);
        ++slot.seeksSent;
        slot.info.cursorFrames = frame;
        publish_mirror(entry);
    }

    /// <summary>
    /// True once the mixer slot has applied every SEEK of 'seeksSent' (wrap-safe), so its published
    /// cursor is past the last seek. Until then it still reports where the voice stood before the
    /// seek, and the main thread's cursor (the target) is the one to report. A count ahead of
    /// 'seeksSent' only means the caller holds an older snapshot. Compare the generation first.
    /// </summary>
    [[nodiscard]] static bool seek_landed(const engine_state &state, u32 mixerIndex, u32 seeksSent) noexcept {
        return static_cast<i32>(state.mix.slot_seeks_applied(mixerIndex) - seeksSent) >= 0;
    }

    /*-----------------------------------------------------------------------*/
    // Voice table

    [[nodiscard]] static voice_entry *resolve(engine_state &state, voice_id id) noexcept {
        const u32 index = id.key.index;
        if (!id.is_valid() || index >= VOICE_TABLE_CAPACITY) {
            return nullptr;
        }
        voice_entry &entry = state.voices[index];
        if (!entry.live || entry.generation.load(std::memory_order_acquire) != id.key.generation) {
            return nullptr;
        }
        return &entry;
    }

    [[nodiscard]] static const voice_entry *resolve(const engine_state &state, voice_id id) noexcept {
        const u32 index = id.key.index;
        if (!id.is_valid() || index >= VOICE_TABLE_CAPACITY) {
            return nullptr;
        }
        const voice_entry &entry = state.voices[index];
        if (!entry.live || entry.generation.load(std::memory_order_acquire) != id.key.generation) {
            return nullptr;
        }
        return &entry;
    }

    [[nodiscard]] static u64 played_frames(const engine_state &state, voice_id voice) noexcept {
        const voice_entry *entry = resolve(state, voice);
        if (entry == nullptr || !entry->slot.hasMixerSlot) {
            return 0;
        }
        const auto &slot = entry->slot;
        if (state.mix.slot_generation(slot.mixerIndex) != slot.mixerGeneration) {
            return 0;
        }
        return state.mix.playback_frames(slot.mixerIndex);
    }

    [[nodiscard]] static voice_id id_of(const engine_state &state, u32 entryIndex) noexcept {
        voice_id id = {};
        id.key.index = entryIndex;
        id.key.generation = state.voices[entryIndex].generation.load(std::memory_order_relaxed);
        return id;
    }

    [[nodiscard]] static u32 allocate_entry(engine_state &state) {
        if (state.freeHead == INVALID_INDEX) {
            return INVALID_INDEX;
        }
        const u32 index = state.freeHead;
        voice_entry &entry = state.voices[index];
        state.freeHead = entry.nextFree;
        entry.nextFree = INVALID_INDEX;
        entry.live = true;
        entry.slot = {};
        u32 generation = entry.generation.load(std::memory_order_relaxed) + 1;
        if (generation == 0) {
            generation = 1;
        }
        entry.generation.store(generation, std::memory_order_release);
        ++state.liveVoices;
        return index;
    }

    static void set_mirror_state(voice_entry &entry, voice_state value) noexcept {
        entry.slot.info.state = value;
        entry.state.store(static_cast<u8>(value), std::memory_order_release);
    }

    /*-----------------------------------------------------------------------*/
    // Any-thread mirror (seqlock; one writer, the main thread)

    /// <summary>
    /// Stores 'value' as the snapshot voice() reads. The sequence is odd while the words are being
    /// stored and even once they are complete; a reader that sees a change retries.
    /// </summary>
    static void store_mirror(voice_entry &entry, const voice_mirror &value) noexcept {
        mirror_words words = {};
        std::memcpy(words.data(), &value, sizeof(voice_mirror));
        const u32 sequence = entry.mirrorSequence.load(std::memory_order_relaxed);
        entry.mirrorSequence.store(sequence + 1, std::memory_order_relaxed);
        std::atomic_thread_fence(std::memory_order_release);
        for (usize word = 0; word < MIRROR_WORDS; ++word) {
            entry.mirror[word].store(words[word], std::memory_order_relaxed);
        }
        entry.mirrorSequence.store(sequence + 2, std::memory_order_release);
    }

    /// <summary>
    /// Copies the main-thread state of the voice into the snapshot voice() reads.
    /// </summary>
    static void publish_mirror(voice_entry &entry) noexcept {
        // Every byte is zeroed first, so the padding the words carry is determinate (memory checkers stay quiet;
        // readers ignore those bytes either way). The void pointer tells GCC's -Wclass-memaccess the type's
        // member initialisers are bypassed on purpose: every field is assigned below.
        voice_mirror value;
        std::memset(static_cast<void *>(&value), 0, sizeof(value));
        value.info = entry.slot.info;
        value.mixerIndex = entry.slot.mixerIndex;
        value.mixerGeneration = entry.slot.mixerGeneration;
        value.seeksSent = entry.slot.seeksSent;
        value.hasMixerSlot = entry.slot.hasMixerSlot;
        store_mirror(entry, value);
    }

    static void publish_mirrors(engine_state &state) noexcept {
        for (voice_entry &entry : state.voices) {
            if (entry.live) {
                publish_mirror(entry);
            }
        }
    }

    /// <summary>
    /// Reads a consistent snapshot (the classic seqlock loop) and only ever returns a copy that
    /// passed the sequence check. The writer holds the sequence odd for a handful of stores, so a
    /// read rarely retries; one that keeps meeting the writer (preempted mid-publish) yields its
    /// thread between attempts instead of returning an unchecked copy.
    /// </summary>
    [[nodiscard]] static voice_mirror read_mirror(const voice_entry &entry) noexcept {
        mirror_words words = {};
        for (u32 attempt = 0;; ++attempt) {
            const u32 before = entry.mirrorSequence.load(std::memory_order_acquire);
            if ((before & 1u) == 0) {
                for (usize word = 0; word < MIRROR_WORDS; ++word) {
                    words[word] = entry.mirror[word].load(std::memory_order_relaxed);
                }
                std::atomic_thread_fence(std::memory_order_acquire);
                if (entry.mirrorSequence.load(std::memory_order_relaxed) == before) {
                    break;
                }
            }
            if (attempt >= MIRROR_SPIN_ATTEMPTS) {
                std::this_thread::yield();
            }
        }
        // Through void *: the mirror is trivially copyable, but its default member initialisers would make GCC's
        // -Wclass-memaccess reject a raw copy into it.
        voice_mirror copy = {};
        std::memcpy(static_cast<void *>(&copy), words.data(), sizeof(voice_mirror));
        return copy;
    }

    static void release_stream_slot(engine_state &state, voice_slot &slot) {
        if (slot.stream == nullptr) {
            return;
        }
        stream_slot &stream = *slot.stream;
        slot.stream = nullptr;
        stream.ownerEntry = INVALID_INDEX;
        if (state.refills) {
            state.refills->detach(stream);
        }
        if (!stream.idle()) {
            stream.releasing = true;
            return;
        }
        free_stream_slot(state, stream);
    }

    static void free_stream_slot(engine_state &state, stream_slot &stream) {
        stream.decoder.close();
        stream.encoded.reset();
        stream.job.reset();
        stream.inUse = false;
        stream.releasing = false;
        stream.ownerEntry = INVALID_INDEX;
        stream.clipFrames = 0;
        if (state.streamingVoices.load(std::memory_order_relaxed) > 0) {
            state.streamingVoices.fetch_sub(1, std::memory_order_relaxed);
        }
    }

    static void free_entry(engine_state &state, u32 entryIndex) {
        voice_entry &entry = state.voices[entryIndex];
        if (!entry.live) {
            return;
        }
        if (entry.slot.hasMixerSlot && entry.slot.mixerIndex < MAX_VOICES
          && state.slotOwner[entry.slot.mixerIndex] == entryIndex) {
            state.slotOwner[entry.slot.mixerIndex] = INVALID_INDEX;
        }
        release_reservation(state, entryIndex);
        release_stream_slot(state, entry.slot);
        entry.slot = {};
        entry.live = false;
        set_mirror_state(entry, voice_state::FREE);
        entry.nextFree = state.freeHead;
        state.freeHead = entryIndex;
        --state.liveVoices;
    }

    /*-----------------------------------------------------------------------*/
    // Gain, pan and step of a voice as the mixer should see them

    [[nodiscard]] static f64 step_of(const engine_state &state, const voice_slot &slot) noexcept {
        const f64 mixRate = static_cast<f64>(state.mix.sample_rate());
        return static_cast<f64>(slot.params.pitch) * static_cast<f64>(slot.clipRate) / mixRate
          * static_cast<f64>(slot.pitchRatio);
    }

    [[nodiscard]] static f32 gain_of(const engine_state &state, const voice_slot &slot) noexcept {
        return slot.params.volume * slot.attenuationGain * state.listener.gain;
    }

    [[nodiscard]] static f32 pan_of(const engine_state &state, const voice_slot &slot) noexcept {
        if (!slot.params.spatial) {
            return slot.params.pan;
        }
        const math::vec3 position = slot.hasPosition ? slot.position : state.listener.position;
        return compute_pan(state.listener, position);
    }

    static void refresh_spatial(engine_state &state, voice_slot &slot) noexcept {
        if (!slot.params.spatial) {
            slot.attenuationGain = 1.0f;
            slot.pitchRatio = 1.0f;
            return;
        }
        const math::vec3 position = slot.hasPosition ? slot.position : state.listener.position;
        const spatial_result spatial = compute_spatial(
          state.listener,
          position,
          slot.velocity,
          slot.attenuation,
          state.settings.dopplerFactor,
          state.settings.speedOfSound
        );
        slot.attenuationGain = spatial.gain;
        slot.pitchRatio = spatial.pitchRatio;
    }

    static void send_gain(engine_state &state, voice_slot &slot, u32 rampFrames) {
        const f32 gain = gain_of(state, slot);
        voice_command command = voice_message(slot, command_kind::SET_GAIN);
        command.fadeFrames = rampFrames;
        command.payload.scalar = gain;
        push_command(state, command);
        slot.lastGain = gain;
    }

    static void send_pan(engine_state &state, voice_slot &slot) {
        const f32 pan = pan_of(state, slot);
        voice_command command = voice_message(slot, command_kind::SET_PAN);
        command.fadeFrames = seconds_to_frames(DEFAULT_RAMP_SECONDS, state.mix.sample_rate());
        command.payload.scalar = pan;
        push_command(state, command);
        slot.lastPan = pan;
    }

    static void send_step(engine_state &state, voice_slot &slot) {
        const f64 step = step_of(state, slot);
        voice_command command = voice_message(slot, command_kind::SET_STEP);
        command.payload.step = step;
        push_command(state, command);
        slot.lastStep = step;
    }

    static void update_effective_gain(engine_state &state, voice_slot &slot) noexcept {
        slot.info.effectiveGain = gain_of(state, slot) * state.groups.effective_gain(slot.params.group.index);
    }

    /// <summary>
    /// Pushes whatever changed since the last send (used by the setters and the spatial pass).
    /// </summary>
    static void sync_voice(engine_state &state, voice_slot &slot, bool force) {
        if (!slot.hasMixerSlot) {
            update_effective_gain(state, slot);
            return;
        }
        refresh_spatial(state, slot);
        const u32 ramp = seconds_to_frames(DEFAULT_RAMP_SECONDS, state.mix.sample_rate());
        // Even a very quiet voice must reach silence and be heard again when the listener returns.
        const f32 gain = gain_of(state, slot);
        const bool silenceChanged = (gain == 0.0f) != (slot.lastGain == 0.0f);
        if (force || silenceChanged || std::abs(gain - slot.lastGain) > GAIN_EPSILON) {
            send_gain(state, slot, ramp);
        }
        if (force || std::abs(pan_of(state, slot) - slot.lastPan) > PAN_EPSILON) {
            send_pan(state, slot);
        }
        if (force || std::abs(step_of(state, slot) - slot.lastStep) > STEP_EPSILON * std::max(1.0, slot.lastStep)) {
            send_step(state, slot);
        }
        update_effective_gain(state, slot);
    }

    /*-----------------------------------------------------------------------*/
    // Streaming

    static void schedule_decode(engine_state &state, stream_slot &stream) {
        if (!stream.try_begin_job()) {
            return;
        }
        // A seek can take long (see run_decode_job), so it is LOW: a main thread that waits for other jobs never
        // picks it up. A plain refill is short, and must not queue behind long work while the voice plays.
        const core::jobs::job_priority priority =
          stream.seekPending ? core::jobs::job_priority::LOW : core::jobs::job_priority::NORMAL;
        if (state.settings.jobs == nullptr) {
            stream.run_decode_job();
            return;
        }
        stream_slot *target = &stream;
        stream.job = state.settings.jobs->schedule(
          [target]() {
              target->run_decode_job();
          },
          priority
        );
    }

    /// <summary>
    /// Starts the decode job when the ring has room for another chunk. Without a job system the job has run when
    /// this returns.
    /// </summary>
    static void feed_stream(engine_state &state, stream_slot &stream) {
        if (!stream.idle() || stream.ring.end_of_stream()) {
            return;
        }
        if (stream.ring.free_frames() >= STREAM_CHUNK_FRAMES) {
            schedule_decode(state, stream);
        }
    }

    /// <summary>
    /// Hands a seek to a decode job and starts that job. No job may be in flight, and the ring is empty and at its
    /// start: the voice then waits in seek_phase::WAIT_SEEK for finish_stream_seek().
    /// </summary>
    static void begin_stream_seek(engine_state &state, stream_slot &stream, u64 target, u64 requested, bool atStart) {
        stream.seekPending = true;
        stream.seekAtStart = atStart;
        stream.seekTarget = target;
        stream.seekRequested = requested;
        schedule_decode(state, stream);
    }

    /// <summary>
    /// Takes the position the decode job's seek landed on, once that job has finished; false while it runs.
    /// </summary>
    [[nodiscard]] static bool finish_stream_seek(voice_slot &slot, const stream_slot &stream) noexcept {
        if (!stream.idle()) {
            return false;
        }
        // Where the next decoded chunk starts, whether or not the seek landed: the SEEK sent once the ring is
        // primed and the reported cursor must match the audio.
        slot.seekFrame = stream.decoderStart;
        if (slot.hasMixerSlot) {
            slot.seekPhase = seek_phase::WAIT_PRIME;
        } else {
            // No PLAY sent yet: the voice starts from the decoder's new position once primed.
            slot.streamStartFrame = stream.decoderStart;
            slot.info.cursorFrames = slot.streamStartFrame;
            slot.seekPhase = seek_phase::NONE;
        }
        return true;
    }

    /// <summary>
    /// A real output takes over any voices the stand-in already started, including a stream
    /// whose last null refill is still running. New voices register just before PLAY.
    /// </summary>
    static void start_refills(engine_state &state) {
        if (state.nullBackend != nullptr) {
            return;
        }
        state.refills.emplace(std::span<stream_slot>(state.streams), state.refillAlarm);
        for (voice_entry &entry : state.voices) {
            voice_slot &slot = entry.slot;
            if (entry.live && slot.stream != nullptr && slot.hasMixerSlot && slot.seekPhase == seek_phase::NONE) {
                state.refills->attach(*slot.stream);
            }
        }
    }

    [[nodiscard]] static stream_slot *acquire_stream_slot(engine_state &state) noexcept {
        for (stream_slot &stream : state.streams) {
            if (!stream.inUse && stream.idle()) {
                stream.inUse = true;
                stream.releasing = false;
                state.streamingVoices.fetch_add(1, std::memory_order_relaxed);
                return &stream;
            }
        }
        return nullptr;
    }

    /*-----------------------------------------------------------------------*/
    // Mixer slot lifecycle

    /// <summary>
    /// A mixer slot that no voice owns and none waits for.
    /// </summary>
    [[nodiscard]] static u32 find_free_mixer_slot(const engine_state &state) noexcept {
        for (u32 index = 0; index < MAX_VOICES; ++index) {
            if (state.slotOwner[index] == INVALID_INDEX && state.slotReserved[index] == INVALID_INDEX) {
                return index;
            }
        }
        return INVALID_INDEX;
    }

    /// <summary>
    /// Keeps mixer slot 'mixerIndex' for the voice until it starts there: a free slot while the voice's stream
    /// decodes its first chunk, or a stolen one until the mixer acknowledges the end of its occupant. No other
    /// voice takes a reserved slot, so a voice play() accepted is not overtaken by one that was played later or
    /// primed sooner (code sweep F024).
    /// </summary>
    static void reserve_mixer_slot(engine_state &state, u32 entryIndex, u32 mixerIndex) noexcept {
        CONJURE_ASSERT(state.slotReserved[mixerIndex] == INVALID_INDEX, "a mixer slot is kept for one voice at a time");
        voice_slot &slot = state.voices[entryIndex].slot;
        state.slotReserved[mixerIndex] = entryIndex;
        slot.mixerIndex = mixerIndex;
        slot.awaitingSlot = true;
    }

    /// <summary>
    /// Gives back the slot the voice was waiting for, if any: it started there, or it ended before it could.
    /// </summary>
    static void release_reservation(engine_state &state, u32 entryIndex) noexcept {
        voice_slot &slot = state.voices[entryIndex].slot;
        if (slot.awaitingSlot && slot.mixerIndex < MAX_VOICES && state.slotReserved[slot.mixerIndex] == entryIndex) {
            state.slotReserved[slot.mixerIndex] = INVALID_INDEX;
        }
        slot.awaitingSlot = false;
    }

    static void start_mixer_voice(engine_state &state, u32 entryIndex, u32 mixerIndex) {
        voice_entry &entry = state.voices[entryIndex];
        voice_slot &slot = entry.slot;

        u32 generation = state.slotGeneration[mixerIndex] + 1;
        if (generation == 0) {
            generation = 1;
        }
        release_reservation(state, entryIndex);
        state.slotGeneration[mixerIndex] = generation;
        state.slotOwner[mixerIndex] = entryIndex;
        slot.mixerIndex = mixerIndex;
        slot.mixerGeneration = generation;
        slot.seeksSent = 0;                  // the mixer zeroes its count on PLAY
        slot.resumesSent = 0;
        slot.hasMixerSlot = true;

        refresh_spatial(state, slot);

        voice_command command = {};
        command.kind = command_kind::PLAY;
        command.voiceIndex = mixerIndex;
        command.generation = generation;
        command.groupIndex = slot.params.group.index;
        play_payload &play = command.payload.play;
        play.pcm = slot.pcm.get();
        play.stream = slot.stream != nullptr ? &slot.stream->ring : nullptr;
        play.gain = gain_of(state, slot);
        play.pan = pan_of(state, slot);
        play.step = step_of(state, slot);
        play.clipFrames = slot.clipFrames;
        play.loop = slot.params.loop;
        // Seeded from params.startPaused by play(), then follows pause() / resume() while the voice
        // waits for its slot.
        play.startPaused = slot.userPaused;
        play.downmix = slot.params.spatial && slot.channels == 2;
        play.channels = slot.channels;

        const f64 startFrames = slot.params.startSeconds * static_cast<f64>(slot.clipRate);
        play.startFrame = slot.stream != nullptr
          ? slot.streamStartFrame
          : static_cast<u64>(std::clamp(startFrames, 0.0, static_cast<f64>(slot.clipFrames)));
        if (slot.stream != nullptr && state.refills) {
            state.refills->attach(*slot.stream);
        }
        push_command(state, command);

        slot.lastGain = play.gain;
        slot.lastPan = play.pan;
        slot.lastStep = play.step;
        slot.info.cursorFrames = play.startFrame;
        update_effective_gain(state, slot);
        set_mirror_state(entry, play.startPaused ? voice_state::PAUSED : voice_state::PLAYING);
    }

    /// <summary>
    /// Marks a voice ended (FINISHED or STOPPED), publishes it once and frees its mixer slot. Stolen
    /// and released voices are erased right away; one-shots wait for end_frame().
    /// </summary>
    static void on_voice_ended(engine_state &state, u32 entryIndex, voice_state terminal, u64 cursor) {
        voice_entry &entry = state.voices[entryIndex];
        voice_slot &slot = entry.slot;
        if (!entry.live || is_terminal_state(slot.info.state)) {
            return;
        }
        slot.info.cursorFrames = cursor;
        set_mirror_state(entry, terminal);
        if (state.activeVoices > 0) {
            --state.activeVoices;
        }
        if (!slot.reported) {
            slot.reported = true;
            state.finished.push_back(id_of(state, entryIndex));
        }
        if (slot.hasMixerSlot && slot.mixerIndex < MAX_VOICES && state.slotOwner[slot.mixerIndex] == entryIndex) {
            state.slotOwner[slot.mixerIndex] = INVALID_INDEX;
        }
        slot.hasMixerSlot = false;
        release_reservation(state, entryIndex);
        release_stream_slot(state, slot);
        if (slot.stolen || slot.releaseRequested) {
            free_entry(state, entryIndex);
            return;
        }
        publish_mirror(entry);
    }

    static void drain_events(engine_state &state) {
        voice_event event = {};
        while (state.mix.events().try_pop(event)) {
            state.eventsReceived.fetch_add(1, std::memory_order_relaxed);
            if (event.voiceIndex >= MAX_VOICES) {
                continue;
            }
            const u32 owner = state.slotOwner[event.voiceIndex];
            if (owner == INVALID_INDEX) {
                continue;
            }
            voice_entry &entry = state.voices[owner];
            voice_slot &slot = entry.slot;
            if (!entry.live || slot.mixerGeneration != event.generation) {
                continue;
            }
            switch (event.kind) {
                case event_kind::STARTED:
                    if (slot.info.state == voice_state::PRIMING) {
                        set_mirror_state(entry, slot.userPaused ? voice_state::PAUSED : voice_state::PLAYING);
                    }
                    break;
                case event_kind::FINISHED:
                    on_voice_ended(state, owner, voice_state::FINISHED, event.frame);
                    break;
                case event_kind::STOPPED:
                    on_voice_ended(state, owner, voice_state::STOPPED, event.frame);
                    break;
                case event_kind::PAUSED:
                    // Events can arrive after the user has already reversed the fade.
                    if ((slot.userPaused || slot.seekPhase != seek_phase::NONE)
                      && (slot.info.state == voice_state::PLAYING || slot.info.state == voice_state::PRIMING)) {
                        set_mirror_state(entry, voice_state::PAUSED);
                    }
                    if (slot.seekPhase == seek_phase::WAIT_PAUSE) {
                        slot.seekPhase = seek_phase::WAIT_RESET;
                    }
                    break;
                case event_kind::RESUMED:
                    if (!slot.userPaused && slot.seekPhase == seek_phase::NONE
                      && slot.info.state == voice_state::PAUSED) {
                        set_mirror_state(entry, voice_state::PLAYING);
                    }
                    break;
                case event_kind::LOOPED:
                case event_kind::UNDERRUN:
                    break;
            }
        }
    }

    /// <summary>
    /// Covers dropped events: the mixer's published slot state is authoritative.
    /// </summary>
    static void reconcile(engine_state &state) {
        for (u32 mixerIndex = 0; mixerIndex < MAX_VOICES; ++mixerIndex) {
            const u32 owner = state.slotOwner[mixerIndex];
            if (owner == INVALID_INDEX) {
                continue;
            }
            voice_entry &entry = state.voices[owner];
            if (!entry.live || !entry.slot.hasMixerSlot) {
                continue;
            }
            // A command still waiting in the ring or spill means the slot may not have seen PLAY yet.
            if (state.mix.slot_generation(mixerIndex) != entry.slot.mixerGeneration) {
                continue;
            }
            const voice_state mixerState = state.mix.slot_state(mixerIndex);
            if (is_terminal_state(mixerState)) {
                on_voice_ended(state, owner, mixerState, state.mix.slot_cursor(mixerIndex));
                continue;
            }
            // A SEEK still waiting in the ring leaves the slot's cursor before the target, which is
            // what the mirror holds already.
            if (seek_landed(state, mixerIndex, entry.slot.seeksSent)) {
                entry.slot.info.cursorFrames = state.mix.slot_cursor(mixerIndex);
            }
            if (entry.slot.info.state == voice_state::PRIMING && mixerState == voice_state::PLAYING) {
                set_mirror_state(entry, voice_state::PLAYING);
            }
            if (entry.slot.info.state == voice_state::PRIMING && mixerState == voice_state::PAUSED) {
                set_mirror_state(entry, voice_state::PAUSED);
            }
        }
    }

    /// <summary>
    /// Starts every waiting voice whose reserved slot has become free and whose stream, if any, is primed. Each
    /// voice play() left in PRIMING holds a reservation (reserve_mixer_slot), so the order of the walk decides
    /// nothing: no voice can start on a slot another one waits for.
    /// </summary>
    static void start_pending_voices(engine_state &state) {
        for (u32 entryIndex = 0; entryIndex < VOICE_TABLE_CAPACITY; ++entryIndex) {
            voice_entry &entry = state.voices[entryIndex];
            voice_slot &slot = entry.slot;
            if (!entry.live || slot.hasMixerSlot || slot.info.state != voice_state::PRIMING) {
                continue;
            }
            // A pending seek repositions the stream first (streaming_pass); starting now would
            // play the chunk decoded from the old position.
            if (slot.stream != nullptr
              && (slot.seekPhase != seek_phase::NONE || !slot.stream->primed(state.refills.has_value()))) {
                continue;
            }
            CONJURE_ASSERT(
              slot.awaitingSlot && slot.mixerIndex < MAX_VOICES && state.slotReserved[slot.mixerIndex] == entryIndex,
              "a PRIMING voice without a mixer slot holds the reservation play() made"
            );
            if (!slot.awaitingSlot || slot.mixerIndex >= MAX_VOICES) {
                continue;
            }
            if (state.slotOwner[slot.mixerIndex] != INVALID_INDEX) {
                continue;   // the stolen voice has not ended yet
            }
            start_mixer_voice(state, entryIndex, slot.mixerIndex);
        }
    }

    /// <summary>
    /// True when nothing reads the voice's stream ring: the voice has no mixer slot yet, or the
    /// mixer has published PAUSED after the last RESUME for this occupant. The mixer releases PAUSED
    /// only once the fade has stopped reading. Check the resume count first so that a PAUSED left
    /// over from before a queued RESUME cannot let the main thread reset the ring while it is read.
    /// </summary>
    [[nodiscard]] static bool stream_reader_idle(const engine_state &state, const voice_slot &slot) noexcept {
        if (!slot.hasMixerSlot) {
            return true;
        }
        if (slot.mixerIndex >= MAX_VOICES || state.mix.slot_generation(slot.mixerIndex) != slot.mixerGeneration) {
            return false;
        }
        const mixer_voice &voice = state.mix.slot(slot.mixerIndex);
        return voice.resumesApplied.load(std::memory_order_acquire) == slot.resumesSent
          && state.mix.slot_state(slot.mixerIndex) == voice_state::PAUSED;
    }

    /// <summary>
    /// The streamed-voice seek state machine and the chunk refills.
    /// </summary>
    static void streaming_pass(engine_state &state) {
        for (stream_slot &stream : state.streams) {
            if (stream.releasing) {
                if (stream.idle()) {
                    free_stream_slot(state, stream);
                }
                continue;
            }
            if (!stream.inUse || stream.ownerEntry == INVALID_INDEX) {
                continue;
            }
            voice_entry &entry = state.voices[stream.ownerEntry];
            voice_slot &slot = entry.slot;
            if (!entry.live) {
                continue;
            }
            const bool ending = slot.info.state == voice_state::STOPPING || is_terminal_state(slot.info.state);
            if (ending && slot.seekPhase != seek_phase::NONE) {
                // stop() or a steal after the seek: the voice ends where it stands (the mixer ends a
                // paused voice at once), so the seek is dropped. Resetting the ring and sending SEEK
                // with RESUME now would report a stopping voice PLAYING again.
                slot.seekPhase = seek_phase::NONE;
                continue;
            }

            const bool awaitingReset =
              slot.seekPhase == seek_phase::WAIT_PAUSE || slot.seekPhase == seek_phase::WAIT_RESET;
            if (awaitingReset) {
                if (state.refills) {
                    state.refills->detach(stream);
                }
                if (!stream.idle() || !stream_reader_idle(state, slot)) {
                    continue;
                }
                // No producer writes and nothing pops: both ends are ours for the reset. The decoder is the next
                // job's, which seeks it before its first chunk (3.7).
                stream.ring.reset(stream.channels);
                const u64 lastFrame = stream.clipFrames > 0 ? stream.clipFrames - 1 : 0;
                const u64 requestedFrame = slot.seekFrame;
                begin_stream_seek(state, stream, std::min(requestedFrame, lastFrame), requestedFrame, false);
                slot.seekPhase = seek_phase::WAIT_SEEK;
            }

            if (slot.seekPhase == seek_phase::WAIT_SEEK && !finish_stream_seek(slot, stream)) {
                continue;   // the job that seeks has not finished
            }

            if (slot.seekPhase == seek_phase::WAIT_PRIME && stream.primed(state.refills.has_value())) {
                if (state.refills) {
                    state.refills->attach(stream);
                }
                push_seek(state, entry, slot.seekFrame);
                if (!slot.userPaused) {
                    push_resume(state, slot, true);
                    set_mirror_state(entry, voice_state::PLAYING);
                }
                slot.seekPhase = seek_phase::NONE;
            }

            if (!state.refills && (slot.seekPhase == seek_phase::NONE || slot.seekPhase == seek_phase::WAIT_PRIME)) {
                feed_stream(state, stream);
            }
        }
    }

    static void spatial_pass(engine_state &state) {
        for (u32 entryIndex = 0; entryIndex < VOICE_TABLE_CAPACITY; ++entryIndex) {
            voice_entry &entry = state.voices[entryIndex];
            voice_slot &slot = entry.slot;
            if (!entry.live) {
                continue;
            }
            if (!slot.hasMixerSlot || is_terminal_state(slot.info.state) || slot.info.state == voice_state::STOPPING) {
                continue;
            }
            sync_voice(state, slot, false);
        }
    }

    static void count_started_voice(engine_state &state) noexcept {
        ++state.activeVoices;
        if (state.activeVoices > state.peakVoices.load(std::memory_order_relaxed)) {
            state.peakVoices.store(state.activeVoices, std::memory_order_relaxed);
        }
    }

    static void write_null_stats(engine_state &state) {
        if (state.nullBackend == nullptr || (state.standIn == nullptr && state.restartPending)) {
            return;   // no null backend renders, or a restart that is under way has it
        }
        null_backend_stats &stats = state.nullBackend->mutable_stats();
        stats.listener = state.listener;
        stats.activeVoices = state.mix.active_voices();
        stats.underruns = state.mix.underruns();
        stats.commandsApplied = state.mix.commands_applied();
        for (u32 index = 0; index < MAX_VOICES; ++index) {
            const mixer_voice &voice = state.mix.slot(index);
            null_voice_stats &entry = stats.voices[index];
            entry.state = state.mix.slot_state(index);
            entry.cursorFrames = state.mix.slot_cursor(index);
            entry.gain = voice.gainCurrent;
            entry.pan = voice.panCurrent;
            entry.step = voice.step;
            entry.loop = voice.loop;
            entry.groupIndex = voice.groupIndex;
        }
        stats.groups.clear();
        for (const group_info &group : state.groups.infos()) {
            null_group_stats entry = {};
            entry.id = group.id;
            entry.name = group.name;
            entry.gain = group.gain;
            entry.effectiveGain = group.effectiveGain;
            entry.paused = group.paused;
            entry.effectivePaused = group.effectivePaused;
            stats.groups.push_back(entry);
        }
    }

    /*-----------------------------------------------------------------------*/
    // Backend

    /// <summary>
    /// The device's mix callback; 'user' is the engine's state. A real device calls back on a thread of its own
    /// from the moment a search has opened it, while the stand-in still runs the mixer on the main thread. Until
    /// update() has taken the search's result and opened the gate, the device gets zeros and the mixer is not
    /// touched. The acquire pairs with the release in hand_over_to_device(): the callback then sees everything the
    /// main thread did to the mixer before.
    /// </summary>
    static void device_callback(void *user, f32 *output, u32 frameCount) noexcept {
        engine_state &state = *static_cast<engine_state *>(user);
        if (!state.deviceMixes.load(std::memory_order_acquire)) {
            std::fill_n(output, static_cast<usize>(frameCount) * MIX_CHANNELS, 0.0f);
            return;
        }
        state.mix.render(output, frameCount);
    }

    /// <summary>
    /// The backend that drives the mixer now: the stand-in while there is one, the device otherwise.
    /// </summary>
    [[nodiscard]] static audio_backend &rendering_backend(const engine_state &state) noexcept {
        if (state.standIn != nullptr) {
            return *state.standIn;
        }
        return *state.device;
    }

    /// <summary>
    /// Points nullBackend at the backend that renders, or at nothing when that is a real device: write_null_stats()
    /// reads mixer fields that only a callback on the main thread leaves alone. Every change of the rendering
    /// backend calls this.
    /// </summary>
    static void update_null_backend(engine_state &state) noexcept {
        audio_backend &rendering = rendering_backend(state);
        state.nullBackend = rendering.kind() == audio_backend_kind::NULL_BACKEND
          ? static_cast<null_backend *>(&rendering)
          : nullptr;
    }

    /// <summary>
    /// No device opens: a null backend renders from now on, so voices keep finishing, and recover_device() looks
    /// for the device. The device is stopped at this point, so its callback does not run while the gate closes.
    /// </summary>
    static void adopt_stand_in(engine_state &state) {
        state.deviceMixes.store(false, std::memory_order_release);
        // Join the live writer before the null device starts its deterministic job-driven loop.
        state.refills.reset();
        state.standIn = std::make_unique<null_backend>();
        update_null_backend(state);
        state.fellBackToNull.store(true, std::memory_order_relaxed);
        state.recovering = false;
        state.recoveryAttempts = 0;
        state.recoveryTimer = 0.0f;
        state.searchTimer = 0.0f;
        backend_desc desc = state.desc;
        desc.callback = &mixer::render_callback;
        desc.user = &state.mix;
        // The null backend accepts any rate inside the supported range, which the desc already has.
        const core::result<void> started = state.standIn->start(desc);
        CONJURE_ASSERT(started.has_value(), "the null backend cannot refuse a validated desc");
        static_cast<void>(started);
    }

    /// <summary>
    /// The device runs again after a stand-in rendered: it takes the mixer over where the stand-in left it. The
    /// stand-in goes before the gate opens, so the two never mix at the same time.
    /// </summary>
    static void hand_over_to_device(engine_state &state) {
        state.standIn.reset();
        update_null_backend(state);
        start_refills(state);
        state.fellBackToNull.store(false, std::memory_order_relaxed);
        state.backendError.reset();
        state.mix.interrupt_output();
        state.deviceMixes.store(true, std::memory_order_release);
        CONJURE_LOG_INFO(LOG_AUDIO, "audio device found; sound plays again");
    }

    /// <summary>
    /// Closes the device and opens it again: the body of one restart or search, on a job worker when the engine
    /// has a job system and inline otherwise. Until it clears restartInFlight it alone uses the device. One that is
    /// cancelled while it is still queued leaves the device as it is, so closing the engine opens none.
    /// </summary>
    static void restart_device(engine_state &state) {
        if (state.restartCancelled.load(std::memory_order_acquire)) {
            state.restartInFlight.store(false, std::memory_order_release);
            return;
        }
        mixer *activeMixer = state.deviceMixes.load(std::memory_order_relaxed) ? &state.mix : nullptr;
        const core::result<void> restarted = restart_output(*state.device, state.desc, activeMixer);
        if (restarted.has_value()) {
            state.restartError.reset();
        } else {
            state.restartError = restarted.get_error();
        }
        state.restartInFlight.store(false, std::memory_order_release);
    }

    /// <summary>
    /// Begins one restart. Opening a device takes the operating system from tens of milliseconds to seconds, so
    /// it runs as a job and update() goes on without it (#118). The job is LOW, so a main thread that waits for
    /// other jobs of the frame never picks it up.
    /// </summary>
    static void begin_device_restart(engine_state &state) {
        state.restartPending = true;
        state.restartInFlight.store(true, std::memory_order_release);
        if (state.settings.jobs == nullptr) {
            restart_device(state);
            return;
        }
        engine_state *target = &state;
        state.restartJob = state.settings.jobs->schedule(
          [target]() {
              restart_device(*target);
          },
          core::jobs::job_priority::LOW
        );
    }

    /// <summary>
    /// Waits for a restart that is under way, helping with the job meanwhile. Afterwards the device is the main
    /// thread's again, and the next recover_device() takes the result. Every use of the device outside update()
    /// calls this first, and so does the destructor: the job holds the engine's state.
    /// </summary>
    static void await_device_restart(engine_state &state) {
        if (state.restartPending && state.settings.jobs != nullptr) {
            state.settings.jobs->wait(state.restartJob);
        }
    }

    /// <summary>
    /// await_device_restart() for a caller that does not want the result: a restart that is still queued opens
    /// nothing, one that has begun ends first. Without this the caller, which helps with the job, would open the
    /// device itself.
    /// </summary>
    static void cancel_device_restart(engine_state &state) {
        state.restartCancelled.store(true, std::memory_order_release);
        await_device_restart(state);
        state.restartCancelled.store(false, std::memory_order_release);
        state.restartPending = false;
        state.restartJob.reset();
        state.restartError.reset();
    }

    /// <summary>
    /// Takes the result of a restart that has finished: the device runs again, the next attempt follows after
    /// another backoff, or the attempts have run out and a null backend stands in so voices keep finishing. While
    /// one does, the result is a search's: the device takes over, or the next search follows without a word.
    /// </summary>
    static void finish_device_restart(engine_state &state) {
        state.restartPending = false;
        state.restartJob.reset();
        if (state.standIn != nullptr) {
            const bool found = !state.restartError.has_value();
            state.restartError.reset();
            state.searchTimer = 0.0f;
            if (found) {
                state.deviceRestarts.fetch_add(1, std::memory_order_relaxed);
                hand_over_to_device(state);
            }
            return;
        }
        if (!state.restartError.has_value()) {
            state.recovering = false;
            state.deviceRestarts.fetch_add(1, std::memory_order_relaxed);
            CONJURE_LOG_INFO(LOG_AUDIO, "audio device recovered after {} attempt(s)", state.recoveryAttempts);
            state.recoveryAttempts = 0;
            return;
        }
        const core::error failure = *state.restartError;
        state.restartError.reset();
        if (state.recoveryAttempts < state.settings.maxRecoveryAttempts) {
            CONJURE_LOG_DEBUG(
              LOG_AUDIO,
              "audio device restart {}/{} failed: {}",
              state.recoveryAttempts,
              state.settings.maxRecoveryAttempts,
              failure
            );
            return;
        }
        CONJURE_LOG_WARN(
          LOG_AUDIO,
          "audio device could not be recovered after {} attempt(s) ({}); falling back to the null backend and looking "
          "for a device every {} s",
          state.recoveryAttempts,
          failure,
          DEVICE_SEARCH_SECONDS
        );
        state.backendError = failure;
        adopt_stand_in(state);
    }

    /// <summary>
    /// Device loss (docs/design/12_audio.md 3.8, A14). The backend reports LOST once; from then on
    /// the engine owns the retry loop, whatever state the backend publishes after a failed
    /// restart (a failed start() leaves it STOPPED), until a start succeeds or the attempts run
    /// out and a null backend stands in so voices keep finishing. A loss the backend ends by
    /// itself needs no restart: miniaudio moves a device to the new default output on its own and
    /// reports the stop and the start around it. So a loss is a WARN only once the first restart is
    /// due (#414). While a null backend stands in, the device is tried every DEVICE_SEARCH_SECONDS
    /// for as long as the engine lives. Each restart and each search runs as a job
    /// (begin_device_restart), and no second one begins while it is under way.
    /// </summary>
    static void recover_device(engine_state &state, f32 deltaSeconds) {
        state.changeQuietSeconds = std::max(state.changeQuietSeconds - deltaSeconds, 0.0f);
        if (state.restartPending) {
            if (state.restartInFlight.load(std::memory_order_acquire)) {
                return;   // the job has the device; a loss reported meanwhile is the one it is ending
            }
            finish_device_restart(state);
        }
        if (state.standIn != nullptr) {
            state.searchTimer += deltaSeconds;
            if (state.searchTimer >= DEVICE_SEARCH_SECONDS) {
                begin_and_maybe_finish_restart(state);
            }
            return;
        }
        if (!state.recovering) {
            if (state.device->state() != device_state::LOST) {
                state.recoveryTimer = 0.0f;
                return;
            }
            state.mix.interrupt_output();   // the backend may resume on its own
            state.recovering = true;
            state.recoveryAttempts = 0;
            state.recoveryTimer = 0.0f;
            CONJURE_LOG_DEBUG(
              LOG_AUDIO,
              "audio device stopped; waiting {} s for it to come back",
              state.settings.recoveryBackoffSeconds
            );
        } else if (state.device->state() == device_state::RUNNING) {
            // Reopening a device that runs would stall its sound for nothing, and the next loss gets a backoff
            // of its own. One change of output can stop and start the device more than once, so the line is not
            // written again for a while. That time counts from the line: a device that keeps stopping still shows.
            state.recovering = false;
            state.recoveryAttempts = 0;
            state.recoveryTimer = 0.0f;
            if (state.changeQuietSeconds <= 0.0f) {
                state.changeQuietSeconds = state.settings.recoveryBackoffSeconds;
                CONJURE_LOG_INFO(LOG_AUDIO, "audio output changed or came back; sound goes on");
            }
            return;
        }

        state.recoveryTimer += deltaSeconds;
        if (state.recoveryTimer < state.settings.recoveryBackoffSeconds) {
            return;
        }
        state.recoveryTimer = 0.0f;
        if (state.recoveryAttempts == 0) {
            CONJURE_LOG_WARN(
              LOG_AUDIO,
              "audio device lost; opening it again every {} s, up to {} time(s)",
              state.settings.recoveryBackoffSeconds,
              state.settings.maxRecoveryAttempts
            );
        }
        ++state.recoveryAttempts;
        begin_and_maybe_finish_restart(state);
    }

    /// <summary>
    /// Begins a restart and takes its result at once when it is there already.
    /// </summary>
    static void begin_and_maybe_finish_restart(engine_state &state) {
        begin_device_restart(state);
        if (!state.restartInFlight.load(std::memory_order_acquire)) {
            finish_device_restart(state);   // it ran inline, or a worker was done before this line
        }
    }

    /*-----------------------------------------------------------------------*/
    // Voice stealing

    [[nodiscard]] static u32 choose_victim(const engine_state &state, u8 priority) noexcept {
        u32 victim = INVALID_INDEX;
        u8 victimPriority = 0;
        f32 victimGain = 0.0f;
        for (u32 entryIndex = 0; entryIndex < VOICE_TABLE_CAPACITY; ++entryIndex) {
            const voice_entry &entry = state.voices[entryIndex];
            const voice_slot &slot = entry.slot;
            if (!entry.live || !slot.hasMixerSlot || slot.stolen || is_terminal_state(slot.info.state)
              || slot.info.state == voice_state::STOPPING) {
                continue;
            }
            if (slot.params.loop && slot.params.retain) {
                continue;
            }
            if (slot.params.priority > priority) {
                continue;
            }
            const bool better = victim == INVALID_INDEX || slot.params.priority < victimPriority
              || (slot.params.priority == victimPriority && slot.info.effectiveGain < victimGain);
            if (better) {
                victim = entryIndex;
                victimPriority = slot.params.priority;
                victimGain = slot.info.effectiveGain;
            }
        }
        return victim;
    }
};

using helpers = conjure::audio::detail::audio_engine_helpers;

/*===========================================================================*/
/*===========================================================================*/
// audio_settings

core::result<void> audio_settings::validate() const {
    if (sampleRate < MIN_SAMPLE_RATE || sampleRate > MAX_SAMPLE_RATE) {
        return core::make_error(
          audio_error::INVALID_SETTINGS,
          "sample rate {} outside [{}, {}]",
          sampleRate,
          MIN_SAMPLE_RATE,
          MAX_SAMPLE_RATE
        );
    }
    if (periodFrames == 0) {
        return core::make_error(audio_error::INVALID_SETTINGS, "periodFrames must be positive");
    }
    if (!std::isfinite(masterGain) || !std::isfinite(dopplerFactor) || !std::isfinite(speedOfSound)) {
        return core::make_error(
          audio_error::INVALID_SETTINGS,
          "master gain, Doppler factor and speed of sound must be finite"
        );
    }
    if (dopplerFactor < 0.0f || speedOfSound <= 0.0f) {
        return core::make_error(
          audio_error::INVALID_SETTINGS,
          "Doppler factor must be >= 0 and the speed of sound positive"
        );
    }
    if (groups.size() > MAX_GROUPS - 1) {
        return core::make_error(
          audio_error::INVALID_SETTINGS,
          "{} groups listed; at most {} besides master",
          groups.size(),
          MAX_GROUPS - 1
        );
    }

    core::flat_hash_map<core::string_id, usize> byName = {};
    for (usize index = 0; index < groups.size(); ++index) {
        const group_desc &desc = groups[index];
        if (desc.name.is_null()) {
            return core::make_error(audio_error::INVALID_SETTINGS, "group {} has no name", index);
        }
        if (byName.contains(desc.name)) {
            return core::make_error(audio_error::INVALID_SETTINGS, "group '{}' is listed twice", desc.name);
        }
        byName.insert_or_assign(desc.name, index);
    }
    for (const group_desc &desc : groups) {
        if (!desc.parentName.is_null() && !byName.contains(desc.parentName)) {
            return core::make_error(
              audio_error::INVALID_SETTINGS,
              "group '{}' names an unknown parent '{}'",
              desc.name,
              desc.parentName
            );
        }
        if (desc.parentName.is_null() && desc.parent != MASTER_GROUP) {
            return core::make_error(
              audio_error::INVALID_SETTINGS,
              "group '{}' must name its parent (ids do not exist before construction)",
              desc.name
            );
        }
    }
    for (const group_desc &desc : groups) {
        u32 depth = 1;
        core::string_id current = desc.parentName;
        while (!current.is_null()) {
            ++depth;
            if (depth > MAX_GROUP_DEPTH) {
                return core::make_error(
                  audio_error::INVALID_SETTINGS,
                  "group '{}' is part of a cycle or deeper than {}",
                  desc.name,
                  MAX_GROUP_DEPTH
                );
            }
            const auto parentIndex = byName.find(current);
            if (parentIndex == byName.end()) {
                break;
            }
            current = groups[parentIndex->second].parentName;
        }
    }
    return {};
}


/*===========================================================================*/
/*===========================================================================*/
// Constructors and destructors

audio_engine::audio_engine(audio_settings settings) :
    audio_engine(audio_engine_factory::make(std::move(settings), create_backend)) {}

// A delegating constructor need not elide the move from the factory. The device callback
// and refill thread point into the heap state, whose address stays fixed either way.
audio_engine::audio_engine(audio_engine &&) noexcept = default;

audio_engine::audio_engine(
  audio_settings settings,
  std::unique_ptr<audio_backend> device,
  std::optional<core::error> failure
) :
    mState(std::make_unique<state>()) {
    state &engine = *mState;
    engine.settings = std::move(settings);
    engine.device = std::move(device);
    engine.backendError = std::move(failure);

    for (u32 index = 0; index < VOICE_TABLE_CAPACITY; ++index) {
        engine.voices[index].nextFree = index + 1 < VOICE_TABLE_CAPACITY ? index + 1 : INVALID_INDEX;
        // The words start as zeros; a voice() read before the first publish sees the default mirror instead
        // (the slot is still default constructed, so its mirror is the default one).
        helpers::publish_mirror(engine.voices[index]);
    }
    engine.freeHead = 0;
    engine.slotOwner.fill(INVALID_INDEX);
    engine.slotReserved.fill(INVALID_INDEX);
    engine.slotGeneration.fill(0);

    const bool invalid = engine.backendError && engine.backendError->is(audio_error::INVALID_SETTINGS);
    if (invalid) {
        CONJURE_LOG_ERROR(LOG_AUDIO, "invalid audio settings, using the null backend: {}", *engine.backendError);
        engine.settings.sampleRate = std::clamp(engine.settings.sampleRate, MIN_SAMPLE_RATE, MAX_SAMPLE_RATE);
        engine.settings.periodFrames = std::max<u32>(engine.settings.periodFrames, 1);
        engine.settings.dopplerFactor = std::isfinite(engine.settings.dopplerFactor)
          ? std::max(engine.settings.dopplerFactor, 0.0f)
          : 0.0f;
        const bool speedUsable = std::isfinite(engine.settings.speedOfSound) && engine.settings.speedOfSound > 0.0f;
        engine.settings.speedOfSound = speedUsable ? engine.settings.speedOfSound : DEFAULT_SPEED_OF_SOUND;
        engine.settings.masterGain = clamp_group_gain(engine.settings.masterGain);
        engine.settings.groups.clear();
    }
    engine.settings.dopplerFactor = std::min(engine.settings.dopplerFactor, 10.0f);

    engine.mix.set_sample_rate(engine.settings.sampleRate);
    engine.desc.format.sampleRate = engine.settings.sampleRate;
    engine.desc.format.channels = static_cast<u16>(MIX_CHANNELS);
    engine.desc.format.format = sample_format::F32;
    engine.desc.periodFrames = engine.settings.periodFrames;
    engine.desc.deviceName = engine.settings.deviceName;
    engine.desc.callback = &helpers::device_callback;
    engine.desc.user = &engine;

    const audio_backend_kind requested = invalid ? audio_backend_kind::NULL_BACKEND : engine.settings.backend;
    if (engine.backendError && !invalid) {
        // Nothing to look for: this program has no such backend, so the null one is the device for good.
        CONJURE_LOG_WARN(
          LOG_AUDIO,
          "audio backend {} unavailable, using the null backend: {}",
          requested,
          *engine.backendError
        );
        engine.fellBackToNull.store(true, std::memory_order_relaxed);
    }
    helpers::update_null_backend(engine);
    engine.deviceMixes.store(true, std::memory_order_release);
    const core::result<void> deviceStarted = engine.device->start(engine.desc);
    if (!deviceStarted.has_value()) {
        CONJURE_LOG_WARN(
          LOG_AUDIO,
          "audio backend {} failed to start, using the null backend and looking for a device every {} s: {}",
          requested,
          DEVICE_SEARCH_SECONDS,
          deviceStarted.get_error()
        );
        engine.backendError = deviceStarted.get_error();
        helpers::adopt_stand_in(engine);
    } else {
        helpers::start_refills(engine);
    }
    engine.deviceStateMirror.store(
      static_cast<u8>(helpers::rendering_backend(engine).state()),
      std::memory_order_relaxed
    );

    // Groups from settings: parents are named, so create them in dependency order.
    std::vector<bool> created(engine.settings.groups.size(), false);
    bool progress = true;
    while (progress) {
        progress = false;
        for (usize index = 0; index < engine.settings.groups.size(); ++index) {
            if (created[index]) {
                continue;
            }
            const group_desc &desc = engine.settings.groups[index];
            if (!desc.parentName.is_null() && !engine.groups.find(desc.parentName).is_valid()) {
                continue;
            }
            const core::result<group_id> group = create_group(desc);
            if (!group.has_value()) {
                CONJURE_LOG_WARN(LOG_AUDIO, "settings group '{}' not created: {}", desc.name, group.get_error());
            }
            created[index] = true;
            progress = true;
        }
    }
    // validate() rules out unknown parents, so this only reports a parent whose own creation
    // failed at runtime; its subtree must not vanish silently.
    for (usize index = 0; index < engine.settings.groups.size(); ++index) {
        if (!created[index]) {
            const group_desc &desc = engine.settings.groups[index];
            CONJURE_LOG_WARN(
              LOG_AUDIO,
              "settings group '{}' not created: its parent '{}' does not exist",
              desc.name,
              desc.parentName
            );
        }
    }

    set_master_gain(engine.settings.masterGain);
    CONJURE_LOG_INFO(
      LOG_AUDIO,
      "audio engine ready on the {} backend at {} Hz ({} voices, {} groups)",
      helpers::rendering_backend(engine).kind(),
      engine.settings.sampleRate,
      MAX_VOICES,
      engine.groups.live_count()
    );
}

audio_engine::~audio_engine() {
    if (!mState) {
        return;
    }
    state &engine = *mState;

    // A restart that is under way holds this state: it ends here, and one that is still queued opens no device.
    // Then stop the device: afterwards the callback is not running and the rings are ours.
    helpers::cancel_device_restart(engine);
    engine.device->stop();
    engine.refills.reset();

    u32 retained = 0;
    for (voice_entry &entry : engine.voices) {
        if (entry.live && entry.slot.params.retain && !is_terminal_state(entry.slot.info.state)) {
            ++retained;
        }
    }
    if (retained > 0) {
        CONJURE_LOG_INFO(LOG_AUDIO, "audio engine destroyed with {} live retained voice(s)", retained);
    }

    // Decode jobs reference the stream slots; let every one finish before the slots go away.
    for (stream_slot &stream : engine.streams) {
        if (engine.settings.jobs != nullptr && stream.job.is_valid()) {
            engine.settings.jobs->wait(stream.job);
        }
        stream.decoder.close();
    }
}


/*===========================================================================*/
/*===========================================================================*/
// Public methods: backend and device

audio_backend_kind audio_engine::backend_kind() const noexcept {
    return helpers::rendering_backend(*mState).kind();
}

const core::error *audio_engine::last_backend_error() const noexcept {
    return mState->backendError.has_value() ? &*mState->backendError : nullptr;
}

null_backend *audio_engine::null_backend_instance() noexcept {
    return mState->nullBackend;
}

audio_format audio_engine::output_format() const noexcept {
    return mState->desc.format;
}

core::result<std::vector<audio_device_info>> audio_engine::enumerate_devices() const {
    helpers::await_device_restart(*mState);
    return mState->device->enumerate_devices();
}

core::result<void> audio_engine::select_device(std::string_view deviceName) {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "audio_engine::select_device is main-thread only");
    state &engine = *mState;
    // A restart that is under way reads the desc and has the device. It ends first, and its result is dropped:
    // this call decides which device runs.
    helpers::cancel_device_restart(engine);
    const bool stoodIn = engine.standIn != nullptr;
    const std::string previous = engine.desc.deviceName;
    engine.desc.deviceName = std::string(deviceName);
    engine.recovering = false;
    engine.recoveryAttempts = 0;
    engine.searchTimer = 0.0f;
    const core::result<void> started = restart_output(*engine.device, engine.desc, stoodIn ? nullptr : &engine.mix);
    if (started.has_value()) {
        engine.settings.deviceName = engine.desc.deviceName;
        engine.deviceRestarts.fetch_add(1, std::memory_order_relaxed);
        if (stoodIn) {
            helpers::hand_over_to_device(engine);
        }
        return {};
    }
    engine.desc.deviceName = previous;
    const core::result<void> restored = engine.device->start(engine.desc);
    if (restored.has_value()) {
        if (stoodIn) {
            engine.deviceRestarts.fetch_add(1, std::memory_order_relaxed);
            helpers::hand_over_to_device(engine);
        }
    } else if (!stoodIn) {
        CONJURE_LOG_WARN(
          LOG_AUDIO,
          "previous audio device could not be restored either ({}); falling back to the null backend and looking for a "
          "device every {} s",
          restored.get_error(),
          DEVICE_SEARCH_SECONDS
        );
        engine.backendError = restored.get_error();
        helpers::adopt_stand_in(engine);
    }
    return started.get_error();
}

const audio_settings &audio_engine::settings() const noexcept {
    return mState->settings;
}


/*===========================================================================*/
/*===========================================================================*/
// Public methods: frame

void audio_engine::update(f32 deltaSeconds) {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "audio_engine::update is main-thread only");
    state &engine = *mState;
    if (!std::isfinite(deltaSeconds) || deltaSeconds < 0.0f) {
        deltaSeconds = 0.0f;
    }

    helpers::recover_device(engine, deltaSeconds);
    helpers::flush_spill(engine);
    if (engine.standIn != nullptr) {
        engine.standIn->update(deltaSeconds);
    } else if (!engine.restartPending) {
        engine.device->update(deltaSeconds);   // a restart that is under way has the device
    }
    const device_state published = engine.recovering
      ? device_state::LOST
      : helpers::rendering_backend(engine).state();
    engine.deviceStateMirror.store(static_cast<u8>(published), std::memory_order_relaxed);

    helpers::drain_events(engine);
    helpers::reconcile(engine);
    helpers::start_pending_voices(engine);
    helpers::spatial_pass(engine);
    helpers::streaming_pass(engine);
    helpers::start_pending_voices(engine);
    helpers::flush_spill(engine);
    helpers::write_null_stats(engine);
    helpers::publish_mirrors(engine);
}

void audio_engine::end_frame() {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "audio_engine::end_frame is main-thread only");
    state &engine = *mState;

    for (u32 entryIndex = 0; entryIndex < VOICE_TABLE_CAPACITY; ++entryIndex) {
        voice_entry &entry = engine.voices[entryIndex];
        if (entry.live && !entry.slot.params.retain && is_terminal_state(entry.slot.info.state)) {
            helpers::free_entry(engine, entryIndex);
        }
    }
    for (stream_slot &stream : engine.streams) {
        if (stream.releasing && stream.idle()) {
            helpers::free_stream_slot(engine, stream);
        }
    }

    engine.finishedPublished.swap(engine.finished);
    engine.finished.clear();
}

std::span<const voice_id> audio_engine::finished_voices() const noexcept {
    return mState->finishedPublished;
}


/*===========================================================================*/
/*===========================================================================*/
// Public methods: voices

core::result<voice_id> audio_engine::play(const audio_clip &clip, const play_params &params, u32 clipVersion) {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "audio_engine::play is main-thread only");
    state &engine = *mState;
    if (!clip.is_valid()) {
        return core::make_error(audio_error::INVALID_CLIP, "the clip carries no samples for its storage kind");
    }

    const play_params clamped = clamp_play_params(params);
    if (!engine.groups.is_valid(clamped.group)) {
        CONJURE_LOG_TRACE(LOG_AUDIO, "play() with an invalid or stale group id");
        return core::make_error(
          audio_error::INVALID_GROUP,
          "play(): group {}:{} does not exist",
          clamped.group.index,
          clamped.group.generation
        );
    }

    stream_slot *stream = nullptr;
    if (clip.is_streamed()) {
        stream = helpers::acquire_stream_slot(engine);
        if (stream == nullptr) {
            engine.voicesDropped.fetch_add(1, std::memory_order_relaxed);
            return core::make_error(
              audio_error::STREAM_SLOT_LIMIT,
              "all {} streaming voices are in use",
              MAX_STREAMING_VOICES
            );
        }
    }

    const u32 entryIndex = helpers::allocate_entry(engine);
    if (entryIndex == INVALID_INDEX) {
        if (stream != nullptr) {
            helpers::free_stream_slot(engine, *stream);
        }
        engine.voicesDropped.fetch_add(1, std::memory_order_relaxed);
        return core::make_error(audio_error::VOICE_LIMIT_REACHED, "the voice table is full");
    }

    voice_entry &entry = engine.voices[entryIndex];
    voice_slot &slot = entry.slot;
    slot.params = clamped;
    slot.attenuation.model = clamped.attenuation;
    slot.attenuation.minDistance = clamped.minDistance;
    slot.attenuation.maxDistance = clamped.maxDistance;
    slot.attenuation.rolloff = clamped.rolloff;
    slot.userPaused = clamped.startPaused;
    slot.clipRate = clip.info.format.sampleRate;
    slot.clipFrames = clip.info.frameCount;
    slot.channels = clip.info.format.channels;
    slot.info.volume = clamped.volume;
    slot.info.pitch = clamped.pitch;
    slot.info.group = slot.params.group;
    slot.info.loop = clamped.loop;
    slot.info.spatial = clamped.spatial;
    slot.info.retain = clamped.retain;
    slot.info.streamed = clip.is_streamed();
    slot.info.clipVersion = clipVersion;
    slot.info.clipFrames = clip.info.frameCount;

    if (stream != nullptr) {
        // The slot is attached to the entry before anything can fail, so free_entry() releases it
        // on every error path; otherwise a clip that does not open would leak its stream slot.
        slot.stream = stream;
        stream->ownerEntry = entryIndex;
        stream->encoded = clip.encoded;
        stream->channels = clip.info.format.channels;
        stream->clipFrames = clip.info.frameCount;
        stream->loop.store(clamped.loop, std::memory_order_release);
        stream->ring.reset(stream->channels);
        // The cooked header carries the length the importer probed, so a Vorbis stream is not decoded
        // once more just to count it on the main thread.
        const core::result<void> opened = stream->decoder.open(*stream->encoded, clip.info.frameCount);
        if (!opened.has_value()) {
            helpers::free_entry(engine, entryIndex);
            engine.voicesDropped.fetch_add(1, std::memory_order_relaxed);
            return opened.get_error();
        }
        if (stream->decoder.info().frameCount > 0) {
            stream->clipFrames = stream->decoder.info().frameCount;
            slot.clipFrames = stream->clipFrames;
            slot.info.clipFrames = stream->clipFrames;
        }
        const f64 startFrames = clamped.startSeconds * static_cast<f64>(slot.clipRate);
        const u64 startFrame = static_cast<u64>(std::clamp(startFrames, 0.0, static_cast<f64>(slot.clipFrames)));
        slot.streamStartFrame = 0;
        if (startFrame > 0) {
            // The decode job seeks to the start offset before its first chunk, as it does for seek() (code sweep
            // F324). Without a job system it has run when this returns; otherwise streaming_pass() takes its
            // position in a later update, and the voice waits for that in PRIMING.
            helpers::begin_stream_seek(engine, *stream, startFrame, startFrame, true);
            slot.seekPhase = seek_phase::WAIT_SEEK;
            static_cast<void>(helpers::finish_stream_seek(slot, *stream));
        } else {
            helpers::feed_stream(engine, *stream);
        }
    } else {
        slot.pcm = clip.pcm;
    }

    helpers::set_mirror_state(entry, voice_state::PRIMING);
    helpers::count_started_voice(engine);

    const u32 mixerIndex = helpers::find_free_mixer_slot(engine);
    if (mixerIndex == INVALID_INDEX) {
        const u32 victim = helpers::choose_victim(engine, clamped.priority);
        if (victim == INVALID_INDEX) {
            --engine.activeVoices;
            helpers::free_entry(engine, entryIndex);
            engine.voicesDropped.fetch_add(1, std::memory_order_relaxed);
            CONJURE_LOG_TRACE(
              LOG_AUDIO,
              "voice limit reached: {} voices busy and nothing stealable at priority {}",
              MAX_VOICES,
              clamped.priority
            );
            return core::make_error(
              audio_error::VOICE_LIMIT_REACHED,
              "{} voices are busy and none can be stolen",
              MAX_VOICES
            );
        }
        voice_slot &victimSlot = engine.voices[victim].slot;
        victimSlot.stolen = true;
        helpers::reserve_mixer_slot(engine, entryIndex, victimSlot.mixerIndex);
        stop(helpers::id_of(engine, victim), STEAL_FADE_SECONDS);
        helpers::publish_mirror(entry);
        return helpers::id_of(engine, entryIndex);
    }

    if (stream == nullptr || (slot.seekPhase == seek_phase::NONE && stream->primed(engine.refills.has_value()))) {
        helpers::start_mixer_voice(engine, entryIndex, mixerIndex);
    } else {
        // The stream's first chunk is still being decoded. The slot is kept for the voice, so the voices played
        // meanwhile cannot fill the mixer in front of it (code sweep F024).
        helpers::reserve_mixer_slot(engine, entryIndex, mixerIndex);
    }
    helpers::publish_mirror(entry);
    return helpers::id_of(engine, entryIndex);
}

core::result<voice_id> audio_engine::play(const assets::asset_ref<audio_clip> &clip, const play_params &params) {
    const audio_clip *payload = clip.get();
    if (payload == nullptr) {
        return core::make_error(audio_error::CLIP_NOT_LOADED, "clip {} is not loaded", clip.id());
    }
    return play(*payload, params, clip.version());
}

core::result<voice_id> audio_engine::play(std::shared_ptr<const pcm_buffer> pcm, const play_params &params) {
    if (pcm == nullptr || pcm->frame_count() == 0) {
        return core::make_error(audio_error::INVALID_CLIP, "play() needs a non-empty PCM buffer");
    }
    return play(make_pcm_clip(std::move(pcm)), params, 0);
}

void audio_engine::stop(voice_id voice, f32 fadeSeconds) {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "audio_engine::stop is main-thread only");
    state &engine = *mState;
    voice_entry *entry = helpers::resolve(engine, voice);
    if (entry == nullptr) {
        CONJURE_LOG_TRACE(LOG_AUDIO, "stop() on an invalid voice id");
        return;
    }
    voice_slot &slot = entry->slot;
    if (is_terminal_state(slot.info.state) || slot.info.state == voice_state::STOPPING) {
        return;
    }
    if (!slot.hasMixerSlot) {
        // Never reached the mixer (priming or waiting for a slot): it ends here.
        const u32 entryIndex = voice.key.index;
        helpers::on_voice_ended(engine, entryIndex, voice_state::STOPPED, slot.info.cursorFrames);
        return;
    }
    voice_command command = helpers::voice_message(slot, command_kind::STOP);
    command.fadeFrames = seconds_to_frames(fadeSeconds, engine.mix.sample_rate());
    helpers::push_command(engine, command);
    helpers::set_mirror_state(*entry, voice_state::STOPPING);
}

void audio_engine::stop_all(f32 fadeSeconds) {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "audio_engine::stop_all is main-thread only");
    state &engine = *mState;
    for (u32 entryIndex = 0; entryIndex < VOICE_TABLE_CAPACITY; ++entryIndex) {
        if (engine.voices[entryIndex].live) {
            stop(helpers::id_of(engine, entryIndex), fadeSeconds);
        }
    }
}

void audio_engine::pause(voice_id voice) {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "audio_engine::pause is main-thread only");
    state &engine = *mState;
    voice_entry *entry = helpers::resolve(engine, voice);
    if (entry == nullptr) {
        CONJURE_LOG_TRACE(LOG_AUDIO, "pause() on an invalid voice id");
        return;
    }
    voice_slot &slot = entry->slot;
    slot.userPaused = true;
    if (slot.info.state != voice_state::PLAYING) {
        return;
    }
    if (slot.hasMixerSlot) {
        voice_command command = helpers::voice_message(slot, command_kind::PAUSE);
        command.fadeFrames = seconds_to_frames(DEFAULT_RAMP_SECONDS, engine.mix.sample_rate());
        helpers::push_command(engine, command);
    }
    helpers::set_mirror_state(*entry, voice_state::PAUSED);
}

void audio_engine::resume(voice_id voice) {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "audio_engine::resume is main-thread only");
    state &engine = *mState;
    voice_entry *entry = helpers::resolve(engine, voice);
    if (entry == nullptr) {
        CONJURE_LOG_TRACE(LOG_AUDIO, "resume() on an invalid voice id");
        return;
    }
    voice_slot &slot = entry->slot;
    slot.userPaused = false;
    if (slot.info.state != voice_state::PAUSED || slot.seekPhase != seek_phase::NONE) {
        return;
    }
    if (slot.hasMixerSlot) {
        helpers::push_resume(engine, slot, false);
    }
    helpers::set_mirror_state(*entry, voice_state::PLAYING);
}

void audio_engine::release(voice_id voice) {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "audio_engine::release is main-thread only");
    state &engine = *mState;
    voice_entry *entry = helpers::resolve(engine, voice);
    if (entry == nullptr) {
        CONJURE_LOG_TRACE(LOG_AUDIO, "release() on an invalid voice id");
        return;
    }
    if (is_terminal_state(entry->slot.info.state)) {
        helpers::free_entry(engine, voice.key.index);
        return;
    }
    entry->slot.releaseRequested = true;
    stop(voice, DEFAULT_RAMP_SECONDS);
}

void audio_engine::set_volume(voice_id voice, f32 volume) {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "audio_engine::set_volume is main-thread only");
    state &engine = *mState;
    voice_entry *entry = helpers::resolve(engine, voice);
    if (entry == nullptr) {
        CONJURE_LOG_TRACE(LOG_AUDIO, "set_volume() on an invalid voice id");
        return;
    }
    CONJURE_ASSERT(std::isfinite(volume), "set_volume: volume must be finite");
    entry->slot.params.volume = clamp_volume(volume);
    entry->slot.info.volume = entry->slot.params.volume;
    if (entry->slot.hasMixerSlot) {
        helpers::send_gain(engine, entry->slot, seconds_to_frames(DEFAULT_RAMP_SECONDS, engine.mix.sample_rate()));
    }
    helpers::update_effective_gain(engine, entry->slot);
    helpers::publish_mirror(*entry);
}

void audio_engine::set_pitch(voice_id voice, f32 pitch) {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "audio_engine::set_pitch is main-thread only");
    state &engine = *mState;
    voice_entry *entry = helpers::resolve(engine, voice);
    if (entry == nullptr) {
        CONJURE_LOG_TRACE(LOG_AUDIO, "set_pitch() on an invalid voice id");
        return;
    }
    CONJURE_ASSERT(std::isfinite(pitch), "set_pitch: pitch must be finite");
    entry->slot.params.pitch = clamp_pitch(pitch);
    entry->slot.info.pitch = entry->slot.params.pitch;
    if (entry->slot.hasMixerSlot) {
        helpers::send_step(engine, entry->slot);
    }
    helpers::publish_mirror(*entry);
}

void audio_engine::set_pan(voice_id voice, f32 pan) {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "audio_engine::set_pan is main-thread only");
    state &engine = *mState;
    voice_entry *entry = helpers::resolve(engine, voice);
    if (entry == nullptr) {
        CONJURE_LOG_TRACE(LOG_AUDIO, "set_pan() on an invalid voice id");
        return;
    }
    CONJURE_ASSERT(std::isfinite(pan), "set_pan: pan must be finite");
    entry->slot.params.pan = clamp_pan(pan);
    if (entry->slot.hasMixerSlot && !entry->slot.params.spatial) {
        helpers::send_pan(engine, entry->slot);
    }
}

void audio_engine::set_loop(voice_id voice, bool loop) {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "audio_engine::set_loop is main-thread only");
    state &engine = *mState;
    voice_entry *entry = helpers::resolve(engine, voice);
    if (entry == nullptr) {
        CONJURE_LOG_TRACE(LOG_AUDIO, "set_loop() on an invalid voice id");
        return;
    }
    entry->slot.params.loop = loop;
    entry->slot.info.loop = loop;
    if (entry->slot.stream != nullptr) {
        entry->slot.stream->loop.store(loop, std::memory_order_release);
    }
    if (entry->slot.hasMixerSlot) {
        voice_command command = helpers::voice_message(entry->slot, command_kind::SET_LOOP);
        command.payload.flag = loop;
        helpers::push_command(engine, command);
    }
    helpers::publish_mirror(*entry);
}

void audio_engine::set_spatial(voice_id voice, bool spatial) {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "audio_engine::set_spatial is main-thread only");
    state &engine = *mState;
    voice_entry *entry = helpers::resolve(engine, voice);
    if (entry == nullptr) {
        CONJURE_LOG_TRACE(LOG_AUDIO, "set_spatial() on an invalid voice id");
        return;
    }
    if (entry->slot.params.spatial == spatial) {
        return;
    }
    entry->slot.params.spatial = spatial;
    entry->slot.info.spatial = spatial;
    if (entry->slot.hasMixerSlot && entry->slot.channels == 2) {
        // A stereo clip is downmixed to mono before the constant-power pan only while spatial (A10).
        voice_command command = helpers::voice_message(entry->slot, command_kind::SET_DOWNMIX);
        command.payload.flag = spatial;
        helpers::push_command(engine, command);
    }
    helpers::sync_voice(engine, entry->slot, true);
    helpers::publish_mirror(*entry);
}

void audio_engine::set_priority(voice_id voice, u8 priority) {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "audio_engine::set_priority is main-thread only");
    state &engine = *mState;
    voice_entry *entry = helpers::resolve(engine, voice);
    if (entry == nullptr) {
        CONJURE_LOG_TRACE(LOG_AUDIO, "set_priority() on an invalid voice id");
        return;
    }
    entry->slot.params.priority = priority;
}

void audio_engine::set_group(voice_id voice, group_id group) {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "audio_engine::set_group is main-thread only");
    state &engine = *mState;
    voice_entry *entry = helpers::resolve(engine, voice);
    if (entry == nullptr) {
        CONJURE_LOG_TRACE(LOG_AUDIO, "set_group() on an invalid voice id");
        return;
    }
    if (!engine.groups.is_valid(group)) {
        CONJURE_LOG_TRACE(LOG_AUDIO, "set_group() with an invalid group id");
        return;
    }
    entry->slot.params.group = group;
    entry->slot.info.group = group;
    if (entry->slot.hasMixerSlot) {
        voice_command command = helpers::voice_message(entry->slot, command_kind::SET_GROUP);
        command.groupIndex = group.index;
        command.fadeFrames = seconds_to_frames(DEFAULT_RAMP_SECONDS, engine.mix.sample_rate());
        helpers::push_command(engine, command);
    }
    helpers::update_effective_gain(engine, entry->slot);
    helpers::publish_mirror(*entry);
}

void audio_engine::set_position(voice_id voice, math::vec3 position, math::vec3 velocity) {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "audio_engine::set_position is main-thread only");
    state &engine = *mState;
    voice_entry *entry = helpers::resolve(engine, voice);
    if (entry == nullptr) {
        CONJURE_LOG_TRACE(LOG_AUDIO, "set_position() on an invalid voice id");
        return;
    }
    const bool finite = std::isfinite(position.x) && std::isfinite(position.y) && std::isfinite(position.z)
      && std::isfinite(velocity.x) && std::isfinite(velocity.y) && std::isfinite(velocity.z);
    CONJURE_ASSERT(finite, "set_position: position and velocity must be finite");
    if (!finite) {
        return;
    }
    entry->slot.position = position;
    entry->slot.velocity = velocity;
    entry->slot.hasPosition = true;
}

void audio_engine::set_positions(std::span<const voice_transform> transforms) {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "audio_engine::set_positions is main-thread only");
    for (const voice_transform &transform : transforms) {
        set_position(transform.voice, transform.position, transform.velocity);
    }
}

void audio_engine::set_attenuation(voice_id voice, const attenuation_params &params) {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "audio_engine::set_attenuation is main-thread only");
    state &engine = *mState;
    voice_entry *entry = helpers::resolve(engine, voice);
    if (entry == nullptr) {
        CONJURE_LOG_TRACE(LOG_AUDIO, "set_attenuation() on an invalid voice id");
        return;
    }
    entry->slot.attenuation = clamp_attenuation(params);
    entry->slot.params.attenuation = entry->slot.attenuation.model;
    entry->slot.params.minDistance = entry->slot.attenuation.minDistance;
    entry->slot.params.maxDistance = entry->slot.attenuation.maxDistance;
    entry->slot.params.rolloff = entry->slot.attenuation.rolloff;
}

void audio_engine::apply_params(voice_id voice, const play_params &params) {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "audio_engine::apply_params is main-thread only");
    state &engine = *mState;
    voice_entry *entry = helpers::resolve(engine, voice);
    if (entry == nullptr) {
        CONJURE_LOG_TRACE(LOG_AUDIO, "apply_params() on an invalid voice id");
        return;
    }
    const play_params clamped = clamp_play_params(params);
    set_volume(voice, clamped.volume);
    set_pitch(voice, clamped.pitch);
    set_pan(voice, clamped.pan);
    set_loop(voice, clamped.loop);
    set_priority(voice, clamped.priority);
    if (engine.groups.is_valid(clamped.group)) {
        set_group(voice, clamped.group);
    }
    attenuation_params attenuation = {};
    attenuation.model = clamped.attenuation;
    attenuation.minDistance = clamped.minDistance;
    attenuation.maxDistance = clamped.maxDistance;
    attenuation.rolloff = clamped.rolloff;
    set_attenuation(voice, attenuation);
    set_spatial(voice, clamped.spatial);
}

void audio_engine::apply_source(voice_id voice, const audio_source &source, group_id group) {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "audio_engine::apply_source is main-thread only");
    apply_params(voice, play_params_from(source, group));
}

void audio_engine::fade_source(u64 entity, audio_source &source, f32 volume, f32 seconds) {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "audio_engine::fade_source is main-thread only");
    if (!std::isfinite(volume) || !std::isfinite(seconds) || seconds < 0.0f) {
        return;
    }
    const f32 target = clamp_volume(volume);
    if (seconds == 0.0f) {
        cancel_source_fade(entity);
        source.volume = target;
        return;
    }
    // A preceding Play is still waiting for SYNC. Its new voice may not exist yet.
    if (source.playbackRequest != audio_playback_request::PLAY) {
        sync_source_fade(entity, source);
    }
    source_fade fade = {};
    fade.clip = source.clip.id();
    if (source.playbackRequest != audio_playback_request::PLAY) {
        fade.voice = source.handle.voice;
        fade.first = helpers::played_frames(*mState, fade.voice);
    }
    fade.duration = static_cast<f64>(seconds) * static_cast<f64>(mState->mix.sample_rate());
    fade.start = clamp_volume(source.volume);
    fade.last = source.volume;
    fade.target = target;
    mState->fades.insert_or_assign(entity, fade);
}

void audio_engine::reset_fade_cursor(u64 entity) {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "audio_engine::reset_fade_cursor is main-thread only");
    const auto found = mState->fades.find(entity);
    if (found != mState->fades.end()) {
        found->second.voice = {};
        found->second.first = 0;
    }
}

void audio_engine::sync_source_fade(u64 entity, audio_source &source) {
    sync_source_fade(entity, source, false);
}

void audio_engine::sync_source_fade(u64 entity, audio_source &source, bool pendingPlay) {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "audio_engine::sync_source_fade is main-thread only");
    state &engine = *mState;
    if (engine.fades.empty()) {
        return;
    }
    const auto found = engine.fades.find(entity);
    if (found == engine.fades.end()) {
        return;
    }
    auto &fade = found->second;
    const voice_id voice = source.handle.voice;
    const bool automatic = source.playOnStart && !source.handle.started_once();
    if (!voice.is_valid() && (automatic || (pendingPlay && !fade.voice.is_valid()))
      && source.playbackRequest != audio_playback_request::STOP
      && source.clip.id() == fade.clip && source.volume == fade.last) {
        // The clip can take several frames to arrive. A copy can also carry a
        // different entity's playing voice until its first sync. Start at frame zero.
        fade.voice = {};
        fade.first = 0;
        return;
    }
    const auto *entry = helpers::resolve(engine, voice);
    if (source.clip.id() != fade.clip || source.volume != fade.last || (fade.voice.is_valid() && fade.voice != voice)
      || entry == nullptr || is_terminal_state(entry->slot.info.state)
      || entry->slot.info.state == voice_state::STOPPING || source.playbackRequest == audio_playback_request::STOP) {
        engine.fades.erase(found);
        return;
    }
    fade.voice = voice;
    const u64 played = helpers::played_frames(engine, voice);
    if (played <= fade.first) {
        return;
    }
    const f64 elapsed = static_cast<f64>(played - fade.first);
    if (elapsed >= fade.duration) {
        source.volume = fade.target;
        engine.fades.erase(found);
        return;
    }
    source.volume = std::lerp(fade.start, fade.target, static_cast<f32>(elapsed / fade.duration));
    fade.last = source.volume;
}

void audio_engine::cancel_source_fade(u64 entity) {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "audio_engine::cancel_source_fade is main-thread only");
    if (!mState->fades.empty()) {
        mState->fades.erase(entity);
    }
}

void audio_engine::seek(voice_id voice, f64 seconds) {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "audio_engine::seek is main-thread only");
    state &engine = *mState;
    voice_entry *entry = helpers::resolve(engine, voice);
    if (entry == nullptr) {
        CONJURE_LOG_TRACE(LOG_AUDIO, "seek() on an invalid voice id");
        return;
    }
    voice_slot &slot = entry->slot;
    if (is_terminal_state(slot.info.state) || slot.info.state == voice_state::STOPPING) {
        return;
    }
    if (!std::isfinite(seconds) || seconds < 0.0) {
        seconds = 0.0;
    }
    const f64 frames = std::round(seconds * static_cast<f64>(slot.clipRate));
    const u64 frame = slot.clipFrames == 0
      ? 0
      : static_cast<u64>(std::clamp(frames, 0.0, static_cast<f64>(slot.clipFrames - 1)));

    if (slot.stream != nullptr) {
        // Every streamed seek goes through streaming_pass(), which resets the ring only once no
        // producer is in flight and nothing pops from it, and has the next job seek the decoder
        // (3.7). A seek issued while one is pending simply retargets it.
        slot.seekFrame = frame;
        if (slot.seekPhase == seek_phase::WAIT_SEEK || slot.seekPhase == seek_phase::WAIT_PRIME) {
            // The ring is refilling from the previous target, or about to: reset it again. A mixer
            // voice is still PAUSED in these phases, so the reader stays idle for the reset.
            slot.seekPhase = seek_phase::WAIT_RESET;
            return;
        }
        if (slot.seekPhase != seek_phase::NONE) {
            return;
        }
        if (!slot.hasMixerSlot || slot.info.state == voice_state::PAUSED) {
            slot.seekPhase = seek_phase::WAIT_RESET;
            return;
        }
        slot.seekPhase = seek_phase::WAIT_PAUSE;
        helpers::push_command(engine, helpers::voice_message(slot, command_kind::PAUSE));
        return;
    }

    if (!slot.hasMixerSlot) {
        slot.params.startSeconds = seconds;
        return;
    }
    helpers::push_seek(engine, *entry, frame);
}

bool audio_engine::is_valid(voice_id voice) const noexcept {
    const u32 index = voice.key.index;
    if (!voice.is_valid() || index >= VOICE_TABLE_CAPACITY) {
        return false;
    }
    const voice_entry &entry = mState->voices[index];
    if (entry.generation.load(std::memory_order_acquire) != voice.key.generation) {
        return false;
    }
    return static_cast<voice_state>(entry.state.load(std::memory_order_acquire)) != voice_state::FREE;
}

bool audio_engine::is_playing(voice_id voice) const noexcept {
    const u32 index = voice.key.index;
    if (!voice.is_valid() || index >= VOICE_TABLE_CAPACITY) {
        return false;
    }
    const voice_entry &entry = mState->voices[index];
    if (entry.generation.load(std::memory_order_acquire) != voice.key.generation) {
        return false;
    }
    return is_active_state(static_cast<voice_state>(entry.state.load(std::memory_order_acquire)));
}

std::optional<voice_info> audio_engine::voice(voice_id voice) const noexcept {
    if (!is_valid(voice)) {
        return std::nullopt;
    }
    const voice_entry &entry = mState->voices[voice.key.index];
    // The state first: the main thread publishes the snapshot before it stores a state that depends
    // on it (push_seek), so the snapshot read after this load is at least that new.
    const voice_state voiceState = static_cast<voice_state>(entry.state.load(std::memory_order_acquire));
    const voice_mirror mirror = helpers::read_mirror(entry);
    if (entry.generation.load(std::memory_order_acquire) != voice.key.generation) {
        return std::nullopt;   // released while the snapshot was taken
    }
    voice_info info = mirror.info;
    info.state = voiceState;
    // The mixer's cursor is live, but it lags a PLAY or SEEK still travelling through the command
    // ring; until the slot has applied both, the snapshot's cursor (the start or seek target) is
    // the one that matches the reported state.
    const bool mixerOwnsCursor = mirror.hasMixerSlot && mirror.mixerIndex < MAX_VOICES
      && !is_terminal_state(info.state)
      && mState->mix.slot_generation(mirror.mixerIndex) == mirror.mixerGeneration
      && helpers::seek_landed(*mState, mirror.mixerIndex, mirror.seeksSent);
    if (mixerOwnsCursor) {
        info.cursorFrames = mState->mix.slot_cursor(mirror.mixerIndex);
    }
    return info;
}

u32 audio_engine::active_voice_count() const noexcept {
    u32 count = 0;
    for (const voice_entry &entry : mState->voices) {
        const voice_state current = static_cast<voice_state>(entry.state.load(std::memory_order_acquire));
        if (current != voice_state::FREE && !is_terminal_state(current)) {
            ++count;
        }
    }
    return count;
}


/*===========================================================================*/
/*===========================================================================*/
// Public methods: listener

void audio_engine::set_listener(const listener_state &listener) {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "audio_engine::set_listener is main-thread only");
    state &engine = *mState;
    engine.listener = clamp_listener(listener);
}

const listener_state &audio_engine::listener() const noexcept {
    return mState->listener;
}


/*===========================================================================*/
/*===========================================================================*/
// Public methods: groups

core::result<void> audio_engine::replace_project_groups(std::vector<group_desc> requested) {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "audio_engine::replace_project_groups is main-thread only");
    auto &current = mState->settings.groups;
    if (requested == current) {
        return {};
    }
    audio_settings proposed = {};
    proposed.groups = std::move(requested);
    CONJURE_TRY(proposed.validate());

    // A module may have added other groups between sessions. Never retire one to make room or
    // borrow its name. Validate the complete new tree before sending a single command to the mixer.
    std::vector<group_id> old = {};
    for (const auto &desc : current) {
        if (const auto id = find_group(desc.name); id.is_valid()) {
            old.push_back(id);
        }
    }
    if (groups().size() - old.size() + proposed.groups.size() > MAX_GROUPS) {
        return core::make_error(audio_error::GROUP_LIMIT_REACHED, "not enough free sound group slots");
    }
    std::vector<usize> order = {};
    std::vector<bool> ready(proposed.groups.size(), false);
    while (order.size() < proposed.groups.size()) {
        const auto previous = order.size();
        for (usize index = 0; index < proposed.groups.size(); ++index) {
            if (ready[index]) {
                continue;
            }
            const auto &desc = proposed.groups[index];
            const auto id = find_group(desc.name);
            if (id.is_valid() && std::ranges::find(old, id) == old.end()) {
                return core::make_error(audio_error::DUPLICATE_GROUP, "sound group '{}' already exists", desc.name);
            }
            if (!desc.parentName.is_null() && !std::ranges::any_of(order, [&](usize parent) {
                return proposed.groups[parent].name == desc.parentName;
            })) {
                continue;
            }
            ready[index] = true;
            order.push_back(index);
        }
        if (order.size() == previous) {
            return core::make_error(audio_error::GROUP_CYCLE, "could not order sound groups by parent");
        }
    }
    // No fallible input remains. Use normal removal so a fading voice follows its parent and an old
    // generation cannot address the next occupant. These operations are exclusive to the main thread.
    for (const auto id : old) {
        CONJURE_TRY(remove_group(id));
    }
    for (const auto index : order) {
        CONJURE_TRY(create_group(proposed.groups[index]));
    }
    current = std::move(proposed.groups);
    return {};
}

core::result<group_id> audio_engine::create_group(const group_desc &desc) {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "audio_engine::create_group is main-thread only");
    state &engine = *mState;
    CONJURE_TRY_ASSIGN(const group_id created, engine.groups.create(desc));
    helpers::push_group_gain(engine, created.index, false);
    // A group created under a paused ancestor starts frozen, so a voice played into it stays silent.
    helpers::push_group_paused(engine, created.index);
    return created;
}

core::result<void> audio_engine::remove_group(group_id group) {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "audio_engine::remove_group is main-thread only");
    state &engine = *mState;
    CONJURE_TRY_ASSIGN(const group_removal removal, engine.groups.remove(group));
    const group_id parent = engine.groups.id_of(removal.parentIndex);

    for (u32 entryIndex = 0; entryIndex < VOICE_TABLE_CAPACITY; ++entryIndex) {
        voice_entry &entry = engine.voices[entryIndex];
        if (!entry.live || entry.slot.params.group.index != group.index) {
            continue;
        }
        entry.slot.params.group = parent;
        entry.slot.info.group = parent;
        if (entry.slot.hasMixerSlot) {
            voice_command command = helpers::voice_message(entry.slot, command_kind::SET_GROUP);
            command.groupIndex = parent.index;
            command.fadeFrames = seconds_to_frames(DEFAULT_RAMP_SECONDS, engine.mix.sample_rate());
            helpers::push_command(engine, command);
        }
        helpers::update_effective_gain(engine, entry.slot);
        helpers::publish_mirror(entry);
    }
    // The children no longer inherit the gain of the retired group: their voices play on, so they ramp to it.
    for (const u8 index : removal.changedGains) {
        helpers::push_group_gain(engine, index, true);
    }
    // The reparented children no longer inherit a pause the retired group held; the retired slot
    // itself reads false now, which clears the mixer's flag for the slot's next occupant.
    for (const u8 index : removal.changedPaused) {
        helpers::push_group_paused(engine, index);
    }
    helpers::push_group_paused(engine, group.index);
    return {};
}

group_id audio_engine::find_group(core::string_id name) const noexcept {
    return mState->groups.find(name);
}

void audio_engine::set_group_gain(group_id group, f32 gain) {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "audio_engine::set_group_gain is main-thread only");
    state &engine = *mState;
    CONJURE_ASSERT(std::isfinite(gain), "set_group_gain: gain must be finite");
    if (!engine.groups.is_valid(group)) {
        CONJURE_LOG_TRACE(LOG_AUDIO, "set_group_gain() with an invalid group id");
        return;
    }
    const group_change_list changed = engine.groups.set_gain(group, gain);
    for (const u8 index : changed) {
        helpers::push_group_gain(engine, index, true);
    }
    for (voice_entry &entry : engine.voices) {
        if (entry.live) {
            helpers::update_effective_gain(engine, entry.slot);
            helpers::publish_mirror(entry);
        }
    }
}

void audio_engine::set_group_paused(group_id group, bool paused) {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "audio_engine::set_group_paused is main-thread only");
    state &engine = *mState;
    if (!engine.groups.is_valid(group)) {
        CONJURE_LOG_TRACE(LOG_AUDIO, "set_group_paused() with an invalid group id");
        return;
    }
    const group_change_list changed = engine.groups.set_paused(group, paused);
    // Every effective flag that changed follows the same transition. The ring and its spill
    // preserve this order, so the last command can start all the fades together.
    for (usize index = 0; index < changed.size(); ++index) {
        helpers::push_group_paused(engine, changed[index], index + 1 < changed.size());
    }
}

std::optional<group_info> audio_engine::group(group_id group) const noexcept {
    return mState->groups.info(group);
}

std::span<const group_info> audio_engine::groups() const noexcept {
    return mState->groups.infos();
}

void audio_engine::set_master_gain(f32 gain) {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "audio_engine::set_master_gain is main-thread only");
    set_group_gain(MASTER_GROUP, gain);
}

void audio_engine::set_paused(bool paused) {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "audio_engine::set_paused is main-thread only");
    state &engine = *mState;
    engine.masterPaused = paused;
    voice_command command = {};
    command.kind = command_kind::SET_MASTER_PAUSED;
    command.fadeFrames = seconds_to_frames(DEFAULT_RAMP_SECONDS, engine.mix.sample_rate());
    command.payload.flag = paused;
    helpers::push_command(engine, command);
}

bool audio_engine::is_paused() const noexcept {
    return mState->masterPaused;
}

audio_engine_stats audio_engine::stats() const noexcept {
    const state &engine = *mState;
    audio_engine_stats stats = {};
    stats.activeVoices = engine.mix.active_voices();
    stats.peakVoices = engine.peakVoices.load(std::memory_order_relaxed);
    stats.streamingVoices = engine.streamingVoices.load(std::memory_order_relaxed);
    stats.voicesDropped = engine.voicesDropped.load(std::memory_order_relaxed);
    stats.commandsSent = engine.commandsSent.load(std::memory_order_relaxed);
    stats.commandsSpilled = engine.commandsSpilled.load(std::memory_order_relaxed);
    stats.eventsReceived = engine.eventsReceived.load(std::memory_order_relaxed);
    stats.eventsDropped = engine.mix.events_dropped();
    stats.renderCalls = engine.mix.render_calls();
    stats.framesRendered = engine.mix.frames_rendered();
    stats.underruns = engine.mix.underruns();
    stats.loops = engine.mix.loops();
    stats.deviceRestarts = engine.deviceRestarts.load(std::memory_order_relaxed);
    stats.fellBackToNull = engine.fellBackToNull.load(std::memory_order_relaxed);
    stats.outputFormat = engine.desc.format;
    stats.deviceState = static_cast<device_state>(engine.deviceStateMirror.load(std::memory_order_relaxed));
    return stats;
}
