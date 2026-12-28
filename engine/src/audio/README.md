# audio

Source fades live in the audio engine, keyed by the emitter's full handle. The mixer publishes played
output frames once per block, excluding pause ramps and missed samples. Audio sync interpolates Volume
from that clock and applies the existing short smoothing ramp. Loops, pitch changes, seeks, and silent
playback do not reset it. Stopping, replacing, or removing the voice clears its fade.
A fade requested after Play waits for that voice, even if the clip loads during Pause. Audio sync still
checks for changes of clip or volume during the wait. The fade clock starts with the voice's first samples.

Mixer, voices, mix groups, 3D spatialisation, the `conjure.audio.clip` asset type with its decoder,
importer and loader, and two backends: `miniaudio` (real devices) and `null` (headless). Binding
design: `docs/design/12_audio.md`; cross-area decisions R7, R43, R50 and R52 of
`docs/design/09_cross_area_resolutions.md`. Target `conjure_audio` (alias `conjure::audio`),
namespace `conjure::audio`, public dependencies `conjure::core` and `conjure::assets`, private
dependency `conjure::thirdparty::miniaudio`. The module never includes `ecs`: the engine's
`audio_subsystem` registers the components and owns `engine.audio_sync` / `engine.audio_finish_one_shots`.

## Public headers (`engine/include/conjure/audio/`)

| Header | Contents |
|---|---|
| `audio.h` | umbrella |
| `log_category.h` | `LOG_AUDIO` (`"audio"`) |
| `audio_error.h` | `audio_error` (18 codes), `audio_error_name`, category `"audio"` |
| `audio_types.h` | constants (`MAX_VOICES` 256, `MAX_GROUPS` 32, `MIX_CHANNELS` 2, `MIX_BLOCK_FRAMES` 256, ring sizes), `sample_format`, `clip_storage`, `clip_encoding`, `audio_backend_kind`, `device_state`, `voice_state`, `attenuation_model`, `audio_format`, `to_string`, `is_active_state`, `is_terminal_state` |
| `clip.h` | `pcm_buffer` (immutable interleaved f32, shared by clip and voices), `clip_info`, `audio_clip`, `make_pcm_clip`, `make_fallback_clip`, `CONJURE_DECLARE_ASSET_TYPE(audio_clip, "conjure.audio.clip")` |
| `decoder.h` | `decode_options`, `sniff_encoding`, `probe`, `decode_to_pcm`, `streaming_decoder` |
| `clip_asset.h` | `clip_blob_header` (32 bytes, `CJAC`), `clip_import_settings` (JSON), `cook_clip`, `read_clip_blob_header`, `load_clip_blob`, `audio_clip_importer`, `audio_clip_loader`, `register_asset_types` |
| `voice.h` | `voice_id` (slot key), `play_params` + `clamp_play_params`, `voice_info` |
| `mix_groups.h` | `group_id`, `MASTER_GROUP`, `group_desc` (parent by id or by `parentName`), `group_info`, `clamp_group_gain` |
| `spatialisation.h` | `listener_state`, `attenuation_params`, `spatial_result`, `compute_attenuation`, `compute_pan`, `compute_doppler_ratio`, `compute_spatial`, `clamp_attenuation`, `clamp_listener` |
| `components.h` | `audio_source` (88 bytes, field order = the C# `AudioSourceData` mirror; `clip` is an `assets::asset_ref<audio_clip>` reflected as `ASSET_REF`), `play_params_from(source, group)`, `source_handle`, `audio_playback_request`, `audio_listener` (4 bytes, gain only, switched by the ECS) + reflection of these and of `attenuation_model` |
| `audio_device.h` | `mix_callback`, `audio_device_info`, `backend_desc`, `NULL_DEVICE_NAME` |
| `audio_backend.h` | `audio_backend` interface, `is_backend_compiled`, `create_backend` |
| `null_backend.h` | `null_voice_stats`, `null_group_stats`, `null_backend_stats`, `null_backend` (`update`, `render_frames`, capture, `virtual_time`) |
| `audio_engine.h` | `audio_settings` (+ `validate`), `voice_transform`, `audio_engine_stats`, `audio_engine` |

Private (`engine/src/audio/`): `spsc_ring.h`, `commands.h`, `stream_ring.{h,cpp}`, `stream_slot.{h,cpp}`, `mixer.{h,cpp}`,
`stream_refills.{h,cpp}`, `group_table.{h,cpp}`, `audio_engine_factory.h`, `device_notification.h`,
`device_restart.h`, `device_watch.h`,
`miniaudio_backend.{h,cpp}`, `decoder_impl.cpp` (the last two are the only
files that include `miniaudio.h`), one `.cpp` per public header.

## How it works

- **Output selection.** The private factory validates the settings and passes a stopped backend
  to the engine. If the requested backend is unavailable in this build, the engine keeps a null
  device. If a backend cannot open its device, a null stand-in renders until a retry succeeds.
- **One mixer, two drivers.** `mixer::render(out, frames)` is the only mixing code. The miniaudio
  data callback calls it on the device thread; `null_backend::update(dt)` calls it on the main
  thread for `round(dt * sampleRate)` frames (fraction carried), in `MIX_BLOCK_FRAMES` blocks. The
  null backend therefore produces bit-identical output to the real one and tests assert on
  captured samples and on the `null_backend_stats` snapshot the engine writes after each update.
- **Lock-free rings.** Main thread -> mixer: `spsc_ring<voice_command, 8192>` (spilled into a vector
  when full, flushed by `update()`, never dropped). Mixer -> main: `spsc_ring<voice_event, 4096>`; an
  overflow is counted and `update()` reconciles from the per-slot atomics (state, cursor,
  generation), so a FINISHED / STOPPED can never be lost. Every command and event carries the mixer
  slot generation; both sides drop mismatches, which makes slot reuse ABA-free.
- **Voices.** The main thread owns a fixed table of 512 entries (twice the mixer slots, so a voice
  waiting for a stolen slot has an id of its own) with atomic generation and state, which is what
  `is_valid` / `is_playing` read from any thread; `voice()` adds a per-entry seqlock snapshot of
  the mirror (`voice_mirror`), stored as relaxed atomic words (its object representation), so a reader
  never copies a struct the main thread is writing; a read retries until the sequence check passes,
  yielding its thread after 64 spins, and never returns an unchecked copy (code sweep F580). The main
  thread republishes it after `play()`, every setter that changes `voice_info` and every `update()`. `play()` clamps the parameters (A15), rejects a stale
  group with `INVALID_GROUP`, takes a free mixer slot or steals the lowest-priority
  non-looping-retained voice (2 ms fade; the new voice waits in PRIMING), pushes PLAY and mirrors
  the state. A voice that waits in PRIMING holds a reservation on its mixer slot (`slotReserved`): the
  stolen slot until the mixer acknowledges the end of its occupant, or the free slot it found while its
  stream decodes its first chunk. No other voice takes a reserved slot, so every voice `play()` accepted
  starts, whatever is played or primed meanwhile (code sweep F024). One-shots are erased by `end_frame()` once acknowledged; retained voices live until
  `release()`. `finished_voices()` publishes every voice that ended during the frame exactly once.
  The mixer publishes a slot's generation last (after its fields and state, release), so the
  main-thread reconcile pass that compares the generation first can never pair a new occupant
  with the previous occupant's terminal state.
- **Gain, pan, pitch.** The main thread computes `volume * attenuation * listenerGain` per voice and
  sends it as `SET_GAIN` (ramped over 5 ms per sample inside the callback); the callback multiplies
  the group's effective gain from a 32-entry table that `SET_GROUP_GAIN` writes. A group gain ramps
  the same way (`gain_ramp`, code sweep F320): `set_group_gain()`, `set_master_gain()` and the
  children `remove_group()` reparents send 5 ms, the table moves on once per block, and both voice
  loops take the value of each frame, so no two neighbouring samples differ by more than the ramp
  allows. The ramp is for sound that is playing: once a block's commands are applied, a ramp ends at
  its target at once in every group that has no voice which was mixed in the last block and still
  plays (`settle_silent_groups`), and `create_group()` never ramps. A voice therefore starts at its
  group's gain, joining any ramp already running for another voice there. A playing voice that
  moves groups (`SET_GROUP`, also for voices of a removed group) ramps over 5 ms from the last
  group gain heard. The voice retains that gain even if the old slot is reused, its gain was
  changing or another move interrupts the first. Mono and downmixed
  spatial voices use constant-power panning (`cos` / `sin` of `(pan + 1) * PI / 4`); flat stereo voices
  use a balance law so a stereo clip at gain `g` renders at amplitude `g`; `set_spatial()` on a
  stereo voice sends `SET_DOWNMIX` so the law follows the flag (A10). Pitch is a per-voice step
  `pitch * clipRate / mixRate * dopplerRatio` through a linear interpolator; cooked PCM keeps its
  source rate (A9).
- **Pausing.** The main-thread voice state and pause flags change immediately. The mixer combines
  the voice, group and master pauses into one 5 ms gain ramp per voice. The cursor advances through
  the fade, holds at silence and resumes from there when all three clear. Reversing a fade takes
  only the time to retrace it. Both PCM and streamed voices stop reading at the exact fade boundary
  even within a block. An underrun holds the cursor and any fade-in until samples arrive. A
  fade-out still runs to silence on mix time. Seeking while paused holds the exact target frame,
  including during a group or master fade-out. A voice reaching the end of the clip during the
  fade finishes normally. A voice that has never mixed starts at its full level after a pause.
  A gap in device output ends any pause fade. `STOP` ends a still-paused silent voice immediately.
  An earlier unpause in the same block lets the requested stop fade run, while a later one has no effect.
  `PLAY` starts paused from the voice's `userPaused` flag alone (seeded from
  `startPaused`), so `resume()` while a voice waits in PRIMING starts it playing.
- **Streaming.** STREAMED clips keep the encoded file; `play()` opens a `streaming_decoder` on one of
  32 stream slots (attached to the voice before the open so a clip that fails to decode releases
  the slot again), each with a 16384-frame SPSC `stream_ring`. The open passes the clip's probed
  `frameCount`, so a Vorbis stream is not decoded once more on the main thread just to count it.
  Priming, seeks and null refills run as jobs, inline without workers. A job fills up to one
  ring in 4096-frame chunks. A seek is `LOW`, a plain decode `NORMAL`. Live output waits for
  the priming job's last write before PLAY. The null backend can play from the first chunk.
- **Live refills (A18).** A dedicated thread visits each registered stream once per scan. It
  writes one chunk if there is space and scans again immediately if more fits. A short loop may
  yield fewer frames because a chunk rewinds at most once. Check frames delivered as well as
  decode time. Without registrations the thread parks. Otherwise the timed wait is 10 ms
  (about 100 wakes per second at idle), allowing for 16 ms on a coarse Windows timer. No timer
  resolution change. At an assumed 1 ms per chunk the budget through a visit is about 26 ms for
  ten streams or 48 ms for 32, plus scanning and scheduling. The 12,288 frames left at the refill
  threshold give 256 ms at 48 kHz and normal speed, 64 ms at four times speed. These estimates
  depend on codec cost, pitch, source rate and callback bursts. They are not deadlines.
- **Stream ownership.** `stream_slot::mWriter` is zero on the main thread. Only LIVE alone lets
  the producer claim FILLING. A job can hand off a playing stand-in stream by clearing JOB while
  keeping LIVE. Withdrawal clears LIVE, allowing a final claim already in progress to finish.
  A seek goes through `seek_phase` in `streaming_pass()`. The ring is reset only once no writer
  owns it and nothing reads it (the voice has no mixer slot yet, or
  the mixer has published PAUSED at silence for this occupant after every queued RESUME, checked
  via `resumesApplied`). The mixer parks a seek immediately and remembers whether the voice was at
  full pause gain. A seek from silence fades back in regardless of which pause lifted or when.
  An audible stream resumes at full level. The next decode job then seeks the decoder before
  its first chunk (`WAIT_SEEK`), because a seek in a compressed stream decodes up to its target,
  which is no work for a frame; then the voice re-primes and resumes. The start offset of `play()`
  goes the same way, and the voice waits for it in PRIMING. A voice without a mixer slot starts
  from the new decoder position (`streamStartFrame`). After that job the target becomes the
  decoder's `position()`, so a seek the decoder refuses (WARN) continues and reports from where the
  decoder stands; a second seek during `WAIT_SEEK` or `WAIT_PRIME` resets the ring again.
- **Groups.** `group_table` keeps the tree (depth <= 8), recomputes effective gains depth-first on
  every change and reports the changed slots; `remove_group` reparents children and voices and
  retires the id (the slot gets a new generation when it is reused). Pause is hierarchical like
  gain (A17, code sweep F319): each slot keeps its own `paused` flag and an `effectivePaused` flag
  (own or the parent's effective one): `create()`
  seeds it from the parent (a group under a paused parent starts frozen), and the same walk
  recomputes it in `set_paused()` and `remove()` (the subtrees of the reparented children drop a
  pause the retired group held). The engine sends `SET_GROUP_PAUSED` with the effective flag for
  each changed slot. `group_info` and `null_group_stats` report both flags. A call to
  `set_group_paused()` marks all but its last command with `moreGroupPauses`. The mixer gathers
  the changed slots in a 32-bit mask across blocks. When the final command arrives, it applies
  their common flag and fade together before mixing any voice. A ring spill, an interrupted
  producer or a block's command budget can delay the whole change. Every affected group still
  starts its fade on the same block. The mixer tests one group flag per voice. The whole-mixer
  pause of `set_paused()` is a separate flag (`SET_MASTER_PAUSED`) and is not part of
  `effectivePaused`. Settings groups name their parents (`group_desc::parentName`) because ids do
  not exist before construction. `replace_project_groups()` swaps those groups for a new list between two
  sessions of Play: it validates the whole list first, keeps the ids of an unchanged one, and never retires
  a group that code created.
- **Device loss.** The miniaudio notification callback only stores `device_state`. The first LOST
  that `update()` observes puts the engine into its own `recovering` state (a failed `start()`
  leaves a backend STOPPED, not LOST, so the backend's state cannot drive the loop). A loss the
  backend ends by itself ends the recovery without a restart, and the next loss gets a backoff of
  its own: miniaudio moves a device to the new default output and reports the stop and the start
  around it (#118). Otherwise the engine restarts the device every `recoveryBackoffSeconds` of frame
  time, with voices frozen and `stats().deviceState == LOST`, until a start succeeds
  (`deviceRestarts`) or after `maxRecoveryAttempts` failures a `null_backend` stands in
  (`fellBackToNull`, WARN) so voices keep finishing (A14). The loss itself is a WARN only when the
  first restart is due; a device that runs again before that is one INFO per backoff (#414). A restart (stop and start) runs as a job when
  `audio_settings::jobs` is set, because the operating system can take seconds to open a device:
  `update()` returns at once and takes the result in a later frame, no second restart begins while
  one is under way, and `select_device()`, `enumerate_devices()` and the destructor wait for it
  first. The job is `LOW`, so a main thread that waits for other jobs of the frame never picks it up.
  Without a job system, or with one that has no workers, it runs inside `update()`. On Windows the miniaudio `start()` sets up
  COM for its own thread (`core::com_scope`) while it opens the device, since a job worker has none.
  A move alone does not count as running (`device_notification.h`): WASAPI reports it before it
  starts the device again, and nothing more when that start fails, so the state stays LOST until the
  device really runs and the restart still follows.
  A device can also stop without a notification: miniaudio leaves it out when the system refuses to stop the
  device, as after an unplug, and on ALSA its thread can go on for ever without an output. So
  `miniaudio_backend::update()` publishes LOST too, when miniaudio says that a `RUNNING` device is stopped or when
  the data callback has not run for 3 s of `update()` time (`device_watch.h`; four periods when that is longer, and
  no single update counts for more than 0.25 s). The backend calls `ma_device_stop()` before `ma_device_uninit()`,
  which alone does not wake such a thread and would wait for it for ever (#414).
  `null_backend::simulate_device_loss()` / `simulate_device_return()` /
  `simulate_failed_device_move()` / `fail_next_starts()` exercise the path headlessly, and `count_starts_in()`
  counts the starts for a test that destroys the engine.
- **Search for a device (#414).** `state.device` is the requested backend for the engine's whole life;
  `state.standIn` is the null backend that renders while the device does not open, and
  `state.nullBackend` points at the one of the two that renders, if it is a null one. While there is a
  stand-in, and only then, `recover_device()` begins the restart job again every
  `DEVICE_SEARCH_SECONDS` (5 s of frame time; the application cuts a longer frame to
  `max_frame_delta_seconds`, 0.1 s by default) after the end of the last try. Failed tries are not logged. `hand_over_to_device()` ends it, from `update()` or
  from `select_device()`. Between the moment the job has opened a real device and that handover two
  threads would run the mixer, so the device's callback (`device_callback`) writes zeros until
  `state.deviceMixes` is set. A queued job reads `state.restartCancelled` before it opens anything.
  Without workers each try blocks `update()` for as long as the system takes to answer.
  Known limits: a try that has begun holds one worker until the system answers, and quitting,
  `select_device()` and `enumerate_devices()` wait for it. The application's shutdown runs every queued job
  before it stops the subsystems (`jobs.wait_idle()`), so a search that is queued at that moment still runs
  once; the destructor cancels it only for an engine that is destroyed without that.
- **Fallback.** Construction never fails: invalid settings or a backend that cannot start fall back to null with
  `last_backend_error()` set; so does `select_device()` when neither the new nor the previous
  device starts. The miniaudio `start()` turns `STARTING` into `RUNNING` with a compare-exchange,
  so a LOST the notification callback stored meanwhile is not overwritten.
- **Decoding.** miniaudio's decoders (WAV, MP3, FLAC built in; Ogg Vorbis through `stb_vorbis`
  compiled into `third_party/src/miniaudio_impl.c`). Vorbis in push mode reports no length, so
  `probe` counts the frames once when the container does not say; `streaming_decoder::open(bytes,
  knownFrameCount)` skips that count when the caller already knows the length. Project files are
  untrusted input: a WAV header that declares more frames than the file can hold (half a byte per
  sample at worst) fails with `DECODE_FAILED`, and `decode_to_pcm` caps its reserve by the file
  size instead of trusting the declared length. A cut WAV reports the whole frames it can play.
  The engine uses that count for duration, looping and the usual limits on seeks and start
  offsets. A direct `streaming_decoder::seek` beyond the cut fails without moving the decoder.
  If no complete frame remains, a positive declaration stays in the metadata so an older
  streamed clip still loads. A zero count would invalidate its header.
- **Clip asset.** `cook_clip` produces the 32-byte `CJAC` header plus f32 samples (PCM) or the
  original file (STREAMED; `auto` switches above `streamThresholdSeconds`). `load_clip_blob` validates
  every header field against the payload (the PCM frame count by division, so a forged count cannot
  wrap into a huge allocation) and opens streamed bytes to check their format against the header
  (with the header's frame count, so a Vorbis stream is not counted). It corrects an older
  streamed WAV's overstated length in memory. `audio_clip_importer` and
  `audio_clip_loader` are thin adapters; the importer warns when `forceMono`, `sampleRate` or
  `normalize` is set on a clip it cooks as STREAMED. The setting `kind` (`music` or `sound`) is there only where a
  person chose one; the editor shows a clip without it as music when it is streamed (`read_clip_blob_header` over the
  cooked file) and as a sound otherwise. Playback never reads it. The loader needs no engine (A6, R43) and its
  fallback is the 0.1 s silent clip. Properties reads the same header for length, channels, sample rate,
  format, payload size and the storage chosen by Automatic. The importer describes the PCM-only settings
  and their dependence on storage, so switching storage can update the editor before the next import.

## Threading model

| Thread | Does |
|---|---|
| Main | every `audio_engine` call except the lock-free readers; every mutating member asserts `core::jobs::is_main_thread()`; the only writer of the `voice_mirror` seqlocks |
| Device (miniaudio data callback) | counts the call (an atomic), then `mixer::render` only: no allocation, lock, log, asset access or decoding; publishes a slot's generation last |
| miniaudio notification callback | at most one atomic store of `device_state` |
| Job workers | `run_decode_job` for priming, seeks and null refills, `restart_device` (exclusive backend access during a restart), importer `import`, loader `load_cpu` |
| Live refill thread | One `core::jobs::dedicated_thread` per live engine. Reads the retained bytes through each registered decoder and writes its ring independently of the job pool and the game loop. |
| Any | `is_valid`, `is_playing` (atomics), `voice()` (atomics plus the seqlock snapshot), `stats()` (relaxed counters; `outputFormat` fixed at construction), `output_format()`, `pcm_buffer` reads, `compute_*` |

An output restart keeps the producer and rings. Switching to a null stand-in joins the producer.
On shutdown the engine drains a restart, stops the device, joins the producer and waits for
decode jobs before closing the decoders.

## Open items (design deviations tracked explicitly)

1. **Hidden fields and JSON.** `audio_source::playbackRequest`, `isPlaying` and `handle` are
   `CONJURE_FIELD_HIDDEN` (inspector) but `core::reflect` serialises every described field, so they
   appear in the reflection JSON; the design's "never serialised" holds at the ECS level, where the
   engine registers `handle` as `TRANSIENT` and resets the three on load (12_audio.md 2.6, 8).

`audio_source`, `play_params_from` and `audio_engine::apply_source` (12_audio.md 2.6, 4.4, R50) landed with
the wave 2 integration once `assets` reflected `asset_ref<T>` as `ASSET_REF` and `core::reflect` learnt
the 24-byte handle; `apply_source(voice, source, group)` is `apply_params(voice, play_params_from(source,
group))`, the group being the caller's `find_group(source.group)` (a null name is MASTER, an invalid group
leaves the voice's group unchanged). The `[audio_device]` cases require `precondition::AUDIO_DEVICE`
(probe in `tests/audio/audio_test_support.cpp`) and skip with exit 77 on a machine without a playback
device.

## Testing

`test_stream_slot.cpp` covers writer ownership and withdrawal. `test_stream_refills.cpp` holds
the worker pool busy and compares two seconds of virtual device output to uninterrupted playback,
including a restart. The virtual alarm advances only between callbacks.

The live engine cases in `test_audio_engine.cpp` supply a silent backend through the same factory.
It calls the mixer only on request. Without game updates the cursor must move more than three
ring lengths after starting, seeking, reusing a stopped stream's slot and returning from a null
stand-in. These cases allow underruns. The virtual device cases check timing and every sample.

`tests/audio/` mirrors every public header (`test_<header>.cpp`) and adds `test_mixer.cpp` (private
hot path through `audio/mixer.h`), `test_device_watch.cpp` (the rule for a device that went silent), `test_source_listener.cpp` (the engine driven the way
`engine.audio_sync` will) and `test_miniaudio_backend.cpp` (`[audio_device]`, skips without a device
through `precondition::AUDIO_DEVICE`; its waits are bounded spins on conditions the device publishes). Clip data is generated
in-test by `wav_builder.h` (16-bit and float WAV, sine / square / ramp). The compressed tones
live in `tests/assets/audio/`. The three F324 and F325 cases for refused seeks cut `tone.mp3`
in half so its Info tag still promises frames the decoder cannot reach. The null backend's
`simulate_device_loss()` / `simulate_device_return()` / `simulate_failed_device_move()` / `fail_next_starts()` hooks cover device-loss
recovery and the null fallback. The `regression - audio review N ...` cases pin the bugs the module review found
(recovery stall, stream slot leak, forged WAV length, STOP on a paused voice, stereo `set_spatial`,
streamed seeks racing a decode job or a pending PAUSE); the `regression - code sweep Fnnn ...`
cases pin the code sweep fixes (STOP under a paused group or master, `resume()` of a waiting
`startPaused` voice, a wrapping PCM frame count, a refused or retargeted streamed seek, a group
pause that reaches descendant groups).

```
python tools/build.py --build-dir build/mod_audio --target conjure_audio_tests --test -R audio
```
