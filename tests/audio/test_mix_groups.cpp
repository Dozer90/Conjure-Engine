#include "conjure/testing/doctest.h"

#include "conjure/testing/log_capture.h"

#include "audio_test_support.h"
#include "wav_builder.h"

#include "conjure/audio/audio_engine.h"
#include "conjure/audio/audio_error.h"
#include "conjure/audio/clip.h"
#include "conjure/audio/mix_groups.h"

#include "conjure/core/string_id.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace conjure;
using namespace conjure::audio;
using namespace conjure::core::literals;

namespace {
    group_desc named(std::string_view name, group_id parent = MASTER_GROUP, f32 gain = 1.0f) {
        group_desc desc = {};
        desc.name = core::string_id(name);
        desc.parent = parent;
        desc.gain = gain;
        return desc;
    }

    std::optional<null_group_stats> group_stats(audio_engine &engine, group_id id) {
        for (const null_group_stats &entry : engine.null_backend_instance()->stats().groups) {
            if (entry.id == id) {
                return entry;
            }
        }
        return std::nullopt;
    }

    voice_id play_loop_in(audio_engine &engine, group_id group) {
        play_params params = {};
        params.group = group;
        params.loop = true;
        params.retain = true;
        const core::result<voice_id> voice = engine.play(testing::make_sine_pcm(440.0, 1.0), params);
        CONJURE_REQUIRE_OK(voice);
        return voice.value();
    }

    constexpr f32 HELD_AMPLITUDE = 0.8f;
    constexpr f64 HELD_LEVEL = static_cast<f64>(HELD_AMPLITUDE);   // the same value, for the f64 sums of a check

    // A stereo clip that holds +HELD_AMPLITUDE for its first half second, so the mix shows the gain itself.
    testing::wav_spec held_spec() {
        testing::wav_spec spec = {};
        spec.shape = testing::wave_shape::SQUARE;
        spec.frequency = 1.0;
        spec.amplitude = HELD_AMPLITUDE;
        spec.channels = 2;
        return spec;
    }

    // Plays the held clip in 'group', from memory or as a stream, and returns the retained voice.
    voice_id play_held_in(audio_engine &engine, group_id group, bool streamed) {
        play_params params = {};
        params.group = group;
        params.retain = true;
        if (!streamed) {
            const core::result<voice_id> voice = engine.play(testing::make_pcm(held_spec()), params);
            CONJURE_REQUIRE_OK(voice);
            return voice.value();
        }
        const testing::wav_spec spec = held_spec();
        audio_clip clip = {};
        clip.info.storage = clip_storage::STREAMED;
        clip.info.encoding = clip_encoding::WAV;
        clip.info.frameCount = spec.frameCount;
        clip.info.format.channels = spec.channels;
        clip.info.format.sampleRate = spec.sampleRate;
        clip.encoded = std::make_shared<const std::vector<byte>>(testing::build_wav(spec));
        const core::result<voice_id> voice = engine.play(clip, params);
        CONJURE_REQUIRE_OK(voice);
        return voice.value();
    }

    // The held signal makes every sample a gain measurement. Check both channels, including both ends.
    void check_fade(null_backend &backend, u32 frames, f64 from, f64 to) {
        backend.set_capture_frames(frames);
        backend.render_frames(frames);
        const std::span<const f32> heard = backend.captured();
        REQUIRE(heard.size() == static_cast<usize>(frames) * MIX_CHANNELS);
        f64 largestError = 0.0;
        for (u32 frame = 0; frame < frames; ++frame) {
            const f64 fraction = static_cast<f64>(frame + 1) / static_cast<f64>(frames);
            const f64 expected = HELD_LEVEL * (from + (to - from) * fraction);
            for (u32 channel = 0; channel < MIX_CHANNELS; ++channel) {
                const f64 sample = static_cast<f64>(heard[frame * MIX_CHANNELS + channel]);
                largestError = std::max(largestError, std::abs(sample - expected));
            }
        }
        CAPTURE(from);
        CAPTURE(to);
        CAPTURE(frames);
        CHECK(largestError < 0.0001);   // includes the streamed clip's 16-bit WAV quantisation
    }

    // Steps two frames and says whether the voice's cursor moved (a looping one-second clip never
    // returns to the same frame within two frames).
    bool advances(audio_engine &engine, voice_id voice) {
        const u64 cursorBefore = engine.voice(voice)->cursorFrames;
        testing::step_frames(engine, 2);
        return engine.voice(voice)->cursorFrames != cursorBefore;
    }
}

TEST_SUITE("audio/mix_groups") {

    TEST_CASE("mix_groups - clamp_group_gain applies [0, 2] and NaN becomes 1") {
        CHECK(clamp_group_gain(-1.0f) == doctest::Approx(0.0));
        CHECK(clamp_group_gain(0.5f) == doctest::Approx(0.5));
        CHECK(clamp_group_gain(3.0f) == doctest::Approx(2.0));
        CHECK(clamp_group_gain(std::numeric_limits<f32>::quiet_NaN()) == doctest::Approx(1.0));
        CHECK(clamp_group_gain(std::numeric_limits<f32>::infinity()) == doctest::Approx(1.0));
    }

    TEST_CASE("mix_groups - the master group always exists") {
        testing::log_capture logs = {};
        audio_engine engine(testing::null_settings());
        const std::optional<group_info> master = engine.group(MASTER_GROUP);
        REQUIRE(master.has_value());
        CHECK(master->id == MASTER_GROUP);
        CHECK(master->name.is_null());
        CHECK_FALSE(master->parent.is_valid());
        CHECK(master->gain == doctest::Approx(1.0));
        CHECK(master->effectiveGain == doctest::Approx(1.0));
        CHECK_FALSE(master->paused);
        CHECK_FALSE(master->effectivePaused);
        CHECK(engine.groups().size() == 1);
        CHECK(engine.find_group(core::string_id()) == MASTER_GROUP);
        CHECK_FALSE(engine.find_group("nothing"_sid).is_valid());
    }

    TEST_CASE("mix_groups - create_group by name with a parent and find_group") {
        testing::log_capture logs = {};
        audio_engine engine(testing::null_settings());
        const core::result<group_id> music = engine.create_group(named("Music", MASTER_GROUP, 0.5f));
        CONJURE_REQUIRE_OK(music);
        const core::result<group_id> ambience = engine.create_group(named("Ambience", music.value(), 0.5f));
        CONJURE_REQUIRE_OK(ambience);
        CHECK(music.value().is_valid());
        CHECK(music.value() != MASTER_GROUP);
        CHECK(engine.find_group("Music"_sid) == music.value());
        CHECK(engine.find_group("Ambience"_sid) == ambience.value());
        CHECK(engine.groups().size() == 3);

        const std::optional<group_info> info = engine.group(ambience.value());
        REQUIRE(info.has_value());
        CHECK(info->parent == music.value());
        CHECK(info->gain == doctest::Approx(0.5));
        CHECK(info->effectiveGain == doctest::Approx(0.25));

        // Parents may also be named, which is how settings declare them.
        group_desc byName = {};
        byName.name = core::string_id("Voices");
        byName.parentName = core::string_id("Ambience");
        const core::result<group_id> voices = engine.create_group(byName);
        CONJURE_REQUIRE_OK(voices);
        CHECK(engine.group(voices.value())->parent == ambience.value());
        CHECK(engine.group(voices.value())->effectiveGain == doctest::Approx(0.25));
    }

    TEST_CASE("mix_groups - effective gain is the product up the chain and a parent change updates children") {
        testing::log_capture logs = {};
        audio_engine engine(testing::null_settings());
        const core::result<group_id> music = engine.create_group(named("Music", MASTER_GROUP, 0.5f));
        const core::result<group_id> inner = engine.create_group(named("Inner", music.value(), 0.5f));
        CONJURE_REQUIRE_OK(music);
        CONJURE_REQUIRE_OK(inner);
        engine.set_master_gain(0.5f);
        CHECK(engine.group(inner.value())->effectiveGain == doctest::Approx(0.125));
        CHECK(engine.group(music.value())->effectiveGain == doctest::Approx(0.25));

        engine.set_group_gain(music.value(), 1.0f);
        CHECK(engine.group(music.value())->gain == doctest::Approx(1.0));
        CHECK(engine.group(music.value())->effectiveGain == doctest::Approx(0.5));
        CHECK(engine.group(inner.value())->effectiveGain == doctest::Approx(0.25));

        engine.update(testing::FRAME_SECONDS);
        const std::optional<null_group_stats> innerStats = group_stats(engine, inner.value());
        REQUIRE(innerStats.has_value());
        CHECK(innerStats->gain == doctest::Approx(0.5));
        CHECK(innerStats->effectiveGain == doctest::Approx(0.25));
        CHECK(innerStats->name == "Inner"_sid);
        const std::optional<null_group_stats> masterStats = group_stats(engine, MASTER_GROUP);
        REQUIRE(masterStats.has_value());
        CHECK(masterStats->gain == doctest::Approx(0.5));

        // Gains are clamped like every other API-boundary value.
        engine.set_group_gain(music.value(), 9.0f);
        CHECK(engine.group(music.value())->gain == doctest::Approx(2.0));
    }

    TEST_CASE("mix_groups - a voice at volume 0.5 in Music (0.5) under master (0.5) renders at 0.125") {
        testing::log_capture logs = {};
        audio_engine engine(testing::null_settings());
        null_backend &backend = *engine.null_backend_instance();
        const core::result<group_id> music = engine.create_group(named("Music", MASTER_GROUP, 0.5f));
        CONJURE_REQUIRE_OK(music);
        engine.set_master_gain(0.5f);

        play_params params = {};
        params.volume = 0.5f;
        params.group = music.value();
        params.loop = true;
        params.retain = true;
        const core::result<voice_id> voice = engine.play(testing::make_sine_pcm(1000.0, 0.5, 1.0f, 2), params);
        CONJURE_REQUIRE_OK(voice);

        testing::step_frames(engine, 6);   // group gain ramps settle
        backend.set_capture_frames(4800);
        testing::step_frames(engine, 6);
        CHECK(testing::peak_of(backend.captured()) == doctest::Approx(0.125).epsilon(0.01));
        CHECK(engine.voice(voice.value())->effectiveGain == doctest::Approx(0.125));
    }

    TEST_CASE("mix_groups - GROUP_LIMIT_REACHED at the 33rd group") {
        testing::log_capture logs = {};
        audio_engine engine(testing::null_settings());
        for (u32 index = 1; index < MAX_GROUPS; ++index) {
            CAPTURE(index);
            CONJURE_REQUIRE_OK(engine.create_group(named("group" + std::to_string(index))));
        }
        CHECK(engine.groups().size() == MAX_GROUPS);
        CONJURE_CHECK_ERROR(engine.create_group(named("one_too_many")), audio_error::GROUP_LIMIT_REACHED);
    }

    TEST_CASE("mix_groups - DUPLICATE_GROUP for a taken or null name") {
        testing::log_capture logs = {};
        audio_engine engine(testing::null_settings());
        CONJURE_REQUIRE_OK(engine.create_group(named("Music")));
        CONJURE_CHECK_ERROR(engine.create_group(named("Music")), audio_error::DUPLICATE_GROUP);
        group_desc unnamed = {};
        CONJURE_CHECK_ERROR(engine.create_group(unnamed), audio_error::DUPLICATE_GROUP);
    }

    TEST_CASE("mix_groups - INVALID_GROUP for an unknown parent and GROUP_CYCLE beyond the depth limit") {
        testing::log_capture logs = {};
        audio_engine engine(testing::null_settings());
        group_id stale = {};
        stale.index = 5;
        stale.generation = 3;
        CONJURE_CHECK_ERROR(engine.create_group(named("Orphan", stale)), audio_error::INVALID_GROUP);
        group_desc unknownParent = named("Orphan");
        unknownParent.parentName = core::string_id("Missing");
        CONJURE_CHECK_ERROR(engine.create_group(unknownParent), audio_error::INVALID_GROUP);

        group_id parent = MASTER_GROUP;
        for (u32 depth = 1; depth <= MAX_GROUP_DEPTH; ++depth) {
            CAPTURE(depth);
            const core::result<group_id> created = engine.create_group(named("depth" + std::to_string(depth), parent));
            CONJURE_REQUIRE_OK(created);
            parent = created.value();
        }
        CONJURE_CHECK_ERROR(engine.create_group(named("too_deep", parent)), audio_error::GROUP_CYCLE);
    }

    TEST_CASE("mix_groups - remove_group moves children and voices to the parent and retires the id") {
        testing::log_capture logs = {};
        audio_engine engine(testing::null_settings());
        const core::result<group_id> music = engine.create_group(named("Music", MASTER_GROUP, 0.5f));
        const core::result<group_id> child = engine.create_group(named("Child", music.value(), 0.5f));
        CONJURE_REQUIRE_OK(music);
        CONJURE_REQUIRE_OK(child);

        play_params params = {};
        params.group = music.value();
        params.retain = true;
        params.loop = true;
        const core::result<voice_id> voice = engine.play(testing::make_sine_pcm(440.0, 0.1), params);
        CONJURE_REQUIRE_OK(voice);
        testing::step_frames(engine, 1);
        CHECK(testing::slot_stats(engine, 0).groupIndex == music.value().index);

        CONJURE_REQUIRE_OK(engine.remove_group(music.value()));
        CHECK_FALSE(engine.group(music.value()).has_value());
        CHECK_FALSE(engine.find_group("Music"_sid).is_valid());
        CHECK(engine.group(child.value())->parent == MASTER_GROUP);
        CHECK(engine.group(child.value())->effectiveGain == doctest::Approx(0.5));
        CHECK(engine.voice(voice.value())->group == MASTER_GROUP);
        testing::step_frames(engine, 1);
        CHECK(testing::slot_stats(engine, 0).groupIndex == MASTER_GROUP.index);

        CONJURE_CHECK_ERROR(engine.remove_group(music.value()), audio_error::INVALID_GROUP);
        engine.set_group_gain(music.value(), 0.1f);   // stale: no-op
        engine.set_group(voice.value(), music.value());
        CHECK(engine.voice(voice.value())->group == MASTER_GROUP);

        // The slot is reused with a new generation, so the old id stays stale.
        const core::result<group_id> reused = engine.create_group(named("Reused"));
        CONJURE_REQUIRE_OK(reused);
        CHECK(reused.value().index == music.value().index);
        CHECK(reused.value().generation != music.value().generation);
        CHECK_FALSE(engine.group(music.value()).has_value());
    }

    TEST_CASE("mix_groups - remove_group(MASTER_GROUP) is refused") {
        testing::log_capture logs = {};
        audio_engine engine(testing::null_settings());
        CONJURE_CHECK_ERROR(engine.remove_group(MASTER_GROUP), audio_error::INVALID_GROUP);
        CHECK(engine.groups().size() == 1);
    }

    TEST_CASE("regression - #374 first playback after a pause preserves the attack") {
        testing::log_capture logs = {};
        audio_engine engine(testing::null_settings());
        null_backend &backend = *engine.null_backend_instance();
        const auto music = engine.create_group(named("Music"));
        CONJURE_REQUIRE_OK(music);
        play_params params = {};
        params.group = music.value();
        params.retain = true;
        SUBCASE("start paused") {
            params.startPaused = true;
        }
        SUBCASE("paused group") {
            engine.set_group_paused(music.value(), true);
        }
        SUBCASE("paused master") {
            engine.set_paused(true);
        }
        const auto voice = engine.play(testing::make_pcm(held_spec()), params);
        CONJURE_REQUIRE_OK(voice);
        testing::step_frames(engine, 1);
        CHECK(engine.voice(voice.value())->cursorFrames == 0);
        engine.resume(voice.value());
        engine.set_group_paused(music.value(), false);
        engine.set_paused(false);
        check_fade(backend, 240, 1.0, 1.0);
        CHECK(engine.voice(voice.value())->cursorFrames == 240);
    }

    TEST_CASE("regression - #374 unpause and stop in one block respect the command order") {
        for (std::string_view layer : {"voice", "group", "master"}) {
            for (const bool stopFirst : {false, true}) {
                CAPTURE(layer);
                CAPTURE(stopFirst);
                testing::log_capture logs = {};
                audio_engine engine(testing::null_settings());
                null_backend &backend = *engine.null_backend_instance();
                const auto music = engine.create_group(named("Music"));
                CONJURE_REQUIRE_OK(music);
                play_params params = {};
                params.group = music.value();
                params.loop = true;
                params.retain = true;
                const auto playing = engine.play(testing::make_pcm(held_spec()), params);
                CONJURE_REQUIRE_OK(playing);
                const voice_id voice = playing.value();
                testing::step_frames(engine, 2);
                const auto pause = [&](bool hold) {
                    if (layer == "master") {
                        engine.set_paused(hold);
                    } else if (layer == "group") {
                        engine.set_group_paused(music.value(), hold);
                    } else if (hold) {
                        engine.pause(voice);
                    } else {
                        engine.resume(voice);
                    }
                };
                pause(true);
                check_fade(backend, 240, 1.0, 0.0);
                const u64 held = engine.voice(voice)->cursorFrames;
                if (stopFirst) {
                    engine.stop(voice, 1.0f);
                    pause(false);
                } else {
                    pause(false);
                    engine.stop(voice, 1.0f);
                }
                backend.set_capture_frames(testing::FRAME_FRAMES);
                testing::step_frames(engine, 1);
                if (stopFirst) {
                    CHECK(engine.voice(voice)->state == voice_state::STOPPED);
                    CHECK(engine.voice(voice)->cursorFrames == held);
                    CHECK(testing::peak_of(backend.captured()) == 0.0f);
                } else {
                    CHECK(engine.voice(voice)->state == voice_state::STOPPING);
                    CHECK(engine.voice(voice)->cursorFrames == held + testing::FRAME_FRAMES);
                    CHECK(testing::peak_of(backend.captured()) > 0.75f);
                    testing::step_frames(engine, 29);
                    CHECK(engine.voice(voice)->state == voice_state::STOPPING);
                    testing::step_frames(engine, 30);
                    CHECK(engine.voice(voice)->state == voice_state::STOPPED);
                }
            }
        }
    }

    TEST_CASE("regression - #374 a streamed seek fades back from a pause in either resume order") {
        for (std::string_view layer : {"voice", "group", "master"}) {
            for (const bool resumeFirst : {false, true}) {
                CAPTURE(layer);
                CAPTURE(resumeFirst);
                testing::log_capture logs = {};
                audio_engine engine(testing::null_settings());
                null_backend &backend = *engine.null_backend_instance();
                const auto music = engine.create_group(named("Music"));
                CONJURE_REQUIRE_OK(music);
                const voice_id voice = play_held_in(engine, music.value(), true);
                testing::step_frames(engine, 2);
                if (layer == "voice") {
                    engine.pause(voice);
                } else if (layer == "master") {
                    engine.set_paused(true);
                } else {
                    engine.set_group_paused(music.value(), true);
                }
                testing::step_frames(engine, 1);
                const auto resume = [&] {
                    if (layer == "voice") {
                        engine.resume(voice);
                    } else if (layer == "master") {
                        engine.set_paused(false);
                    } else {
                        engine.set_group_paused(music.value(), false);
                    }
                };
                if (resumeFirst) {
                    resume();
                }
                engine.seek(voice, 0.25);
                if (!resumeFirst) {
                    resume();
                }
                engine.update(0.0f);
                if (resumeFirst || layer != "voice") {
                    // The old PAUSED predates the queued RESUME. The ring is still the mixer's.
                    CHECK(engine.voice(voice)->cursorFrames != 12000);
                    check_fade(backend, 1, 0.0, 0.0);
                    engine.update(0.0f);
                }
                CHECK(engine.voice(voice)->cursorFrames == 12000);
                check_fade(backend, 240, 0.0, 1.0);
                CHECK(engine.voice(voice)->cursorFrames == 12240);
            }
        }
    }

    TEST_CASE("regression - #374 seeking an audible stream preserves the new attack") {
        testing::log_capture logs = {};
        audio_engine engine(testing::null_settings());
        null_backend &backend = *engine.null_backend_instance();
        const voice_id voice = play_held_in(engine, MASTER_GROUP, true);
        testing::step_frames(engine, 2);
        engine.seek(voice, 0.25);
        check_fade(backend, 1, 0.0, 0.0);
        engine.update(0.0f);
        check_fade(backend, 240, 1.0, 1.0);
        CHECK(engine.voice(voice)->cursorFrames == 12240);
    }

    TEST_CASE("regression - #374 a pause during device loss is silent on return") {
        testing::log_capture logs = {};
        audio_settings settings = testing::null_settings();
        settings.recoveryBackoffSeconds = 2.0f * testing::FRAME_SECONDS;
        audio_engine engine(settings);
        null_backend &backend = *engine.null_backend_instance();
        const voice_id voice = play_held_in(engine, MASTER_GROUP, false);
        testing::step_frames(engine, 2);
        const u64 held = engine.voice(voice)->cursorFrames;
        backend.simulate_device_loss();
        testing::step_frames(engine, 1);
        REQUIRE(engine.stats().deviceState == device_state::LOST);
        engine.pause(voice);
        backend.set_capture_frames(testing::FRAME_FRAMES);
        SUBCASE("restart after backoff") {}
        SUBCASE("automatic device return") {
            backend.simulate_device_return();
        }
        SUBCASE("device selected while lost") {
            CONJURE_REQUIRE_OK(engine.select_device(""));
        }
        testing::step_frames(engine, 1);
        REQUIRE(engine.stats().deviceState == device_state::RUNNING);
        CHECK(engine.voice(voice)->cursorFrames == held);
        CHECK(testing::peak_of(backend.captured()) == 0.0f);
        engine.resume(voice);
        check_fade(backend, 240, 0.0, 1.0);
    }

    TEST_CASE("regression - #374 a group move joins a later gain ramp without a jump") {
        testing::log_capture logs = {};
        audio_engine engine(testing::null_settings());
        null_backend &backend = *engine.null_backend_instance();
        const auto quiet = engine.create_group(named("Quiet", MASTER_GROUP, 0.0f));
        CONJURE_REQUIRE_OK(quiet);
        const voice_id voice = play_held_in(engine, MASTER_GROUP, false);
        testing::step_frames(engine, 2);
        engine.set_group(voice, quiet.value());
        check_fade(backend, 120, 1.0, 0.5);
        engine.set_group_gain(quiet.value(), 1.0f);
        check_fade(backend, 240, 0.5, 1.0);
        check_fade(backend, 64, 1.0, 1.0);
    }

    TEST_CASE("regression - #374 pause and resume reverse from the current level and hold at silence") {
        testing::log_capture logs = {};
        audio_engine engine(testing::null_settings());
        null_backend &backend = *engine.null_backend_instance();
        bool streamed = false;
        SUBCASE("PCM") {}
        SUBCASE("streamed") {
            streamed = true;
        }
        const voice_id voice = play_held_in(engine, MASTER_GROUP, streamed);
        testing::step_frames(engine, 2);
        const u64 start = engine.voice(voice)->cursorFrames;

        engine.pause(voice);
        CHECK(engine.voice(voice)->state == voice_state::PAUSED);
        check_fade(backend, 96, 1.0, 0.6);
        engine.pause(voice);
        check_fade(backend, 24, 0.6, 0.5);
        engine.resume(voice);
        check_fade(backend, 60, 0.5, 0.75);
        engine.resume(voice);
        check_fade(backend, 60, 0.75, 1.0);
        CHECK(engine.voice(voice)->cursorFrames == start + 240);

        engine.pause(voice);
        check_fade(backend, 240, 1.0, 0.0);
        check_fade(backend, 32, 0.0, 0.0);
        CHECK(engine.voice(voice)->cursorFrames == start + 480);
        engine.resume(voice);
        engine.update(0.0f);   // the device's earlier PAUSED event must not undo the resume
        CHECK(engine.voice(voice)->state == voice_state::PLAYING);
        check_fade(backend, 72, 0.0, 0.3);
        engine.pause(voice);
        engine.update(0.0f);   // the RESUMED event cannot undo the later pause either
        CHECK(engine.voice(voice)->state == voice_state::PAUSED);
        check_fade(backend, 72, 0.3, 0.0);
        check_fade(backend, 64, 0.0, 0.0);
        CHECK(engine.voice(voice)->cursorFrames == start + 624);

        engine.seek(voice, 0.25);
        testing::step_frames(engine, 2);
        CHECK(engine.voice(voice)->cursorFrames == 12000);
        CHECK(testing::peak_of(backend.captured()) == 0.0f);
        engine.resume(voice);
        check_fade(backend, 240, 0.0, 1.0);
        CHECK(engine.voice(voice)->cursorFrames == 12240);
    }

    TEST_CASE("regression - #374 voice group and master pauses share one fade and release independently") {
        testing::log_capture logs = {};
        audio_engine engine(testing::null_settings());
        null_backend &backend = *engine.null_backend_instance();
        const auto music = engine.create_group(named("Music"));
        CONJURE_REQUIRE_OK(music);
        const voice_id voice = play_held_in(engine, music.value(), false);
        testing::step_frames(engine, 2);
        const u64 start = engine.voice(voice)->cursorFrames;
        engine.set_paused(true);
        CHECK(engine.is_paused());
        check_fade(backend, 60, 1.0, 0.75);
        engine.set_group_paused(music.value(), true);
        engine.pause(voice);
        check_fade(backend, 180, 0.75, 0.0);
        engine.set_paused(false);
        engine.resume(voice);
        check_fade(backend, 64, 0.0, 0.0);
        CHECK(engine.voice(voice)->cursorFrames == start + 240);
        engine.set_group_paused(music.value(), false);
        check_fade(backend, 240, 0.0, 1.0);
        engine.pause(voice);
        check_fade(backend, 240, 1.0, 0.0);
        engine.set_paused(true);
        engine.set_group_paused(music.value(), true);
        check_fade(backend, 64, 0.0, 0.0);
        engine.set_paused(false);
        engine.set_group_paused(music.value(), false);
        check_fade(backend, 64, 0.0, 0.0);
        CHECK(engine.voice(voice)->cursorFrames == start + 720);
        CHECK(engine.voice(voice)->state == voice_state::PAUSED);
    }

    TEST_CASE("regression - #374 moving a voice or removing its group ramps from the last mixed level") {
        testing::log_capture logs = {};
        audio_engine engine(testing::null_settings());
        null_backend &backend = *engine.null_backend_instance();
        const auto parent = engine.create_group(named("Parent", MASTER_GROUP, 0.5f));
        CONJURE_REQUIRE_OK(parent);
        const auto child = engine.create_group(named("Child", parent.value(), 2.0f));
        CONJURE_REQUIRE_OK(child);
        const voice_id voice = play_held_in(engine, child.value(), false);
        testing::step_frames(engine, 2);
        engine.set_group_gain(child.value(), 1.0f);
        check_fade(backend, 120, 1.0, 0.75);

        SUBCASE("remove and reuse the old slot") {
            CONJURE_REQUIRE_OK(engine.remove_group(child.value()));
            const auto fresh = engine.create_group(named("Fresh", MASTER_GROUP, 0.0f));
            CONJURE_REQUIRE_OK(fresh);
            CHECK(fresh.value().index == child.value().index);
            check_fade(backend, 240, 0.75, 0.5);
        }
        SUBCASE("move again before the first change ends") {
            engine.set_group(voice, parent.value());
            check_fade(backend, 120, 0.75, 0.625);
            engine.set_group(voice, MASTER_GROUP);
            check_fade(backend, 240, 0.625, 1.0);
        }
        SUBCASE("move into a paused group then remove it") {
            const auto quiet = engine.create_group(named("Quiet"));
            CONJURE_REQUIRE_OK(quiet);
            engine.set_group_paused(quiet.value(), true);
            const u64 before = engine.voice(voice)->cursorFrames;
            engine.set_group(voice, quiet.value());
            check_fade(backend, 240, 0.75, 0.0);
            check_fade(backend, 64, 0.0, 0.0);
            CHECK(engine.voice(voice)->cursorFrames == before + 240);
            CONJURE_REQUIRE_OK(engine.remove_group(quiet.value()));
            check_fade(backend, 240, 0.0, 1.0);
        }
    }

    TEST_CASE("regression - #374 a stop at silence wins over a later group removal or unpause in the same block") {
        testing::log_capture logs = {};
        audio_engine engine(testing::null_settings());
        null_backend &backend = *engine.null_backend_instance();
        const auto music = engine.create_group(named("Music"));
        CONJURE_REQUIRE_OK(music);
        const voice_id voice = play_held_in(engine, music.value(), false);
        testing::step_frames(engine, 2);
        bool master = false;
        bool remove = false;
        SUBCASE("remove the paused group") {
            remove = true;
        }
        SUBCASE("unpause the group") {}
        SUBCASE("unpause the master") {
            master = true;
        }
        if (master) {
            engine.set_paused(true);
        } else {
            engine.set_group_paused(music.value(), true);
        }
        check_fade(backend, 240, 1.0, 0.0);
        const u64 held = engine.voice(voice)->cursorFrames;
        engine.stop(voice);
        if (remove) {
            CONJURE_REQUIRE_OK(engine.remove_group(music.value()));
        } else if (master) {
            engine.set_paused(false);
        } else {
            engine.set_group_paused(music.value(), false);
        }
        backend.set_capture_frames(testing::FRAME_FRAMES);
        testing::step_frames(engine, 1);
        CHECK(testing::peak_of(backend.captured()) == 0.0f);
        CHECK(engine.voice(voice)->cursorFrames == held);
        CHECK(engine.voice(voice)->state == voice_state::STOPPED);
        REQUIRE(engine.finished_voices().size() == 1);
        CHECK(engine.finished_voices().front() == voice);
        testing::step_frames(engine, 1);
        CHECK(engine.finished_voices().empty());
    }

    TEST_CASE("regression - #374 a PCM seek during a group or master pause fade holds the target frame") {
        testing::log_capture logs = {};
        audio_engine engine(testing::null_settings());
        null_backend &backend = *engine.null_backend_instance();
        const auto music = engine.create_group(named("Music"));
        CONJURE_REQUIRE_OK(music);
        const voice_id voice = play_held_in(engine, music.value(), false);
        testing::step_frames(engine, 2);
        SUBCASE("group") {
            engine.set_group_paused(music.value(), true);
        }
        SUBCASE("master") {
            engine.set_paused(true);
        }
        check_fade(backend, 60, 1.0, 0.75);
        engine.seek(voice, 0.25);
        check_fade(backend, 256, 0.0, 0.0);
        CHECK(engine.voice(voice)->cursorFrames == 12000);
        if (engine.is_paused()) {
            engine.set_paused(false);
        } else {
            engine.set_group_paused(music.value(), false);
        }
        check_fade(backend, 240, 0.0, 1.0);
        CHECK(engine.voice(voice)->cursorFrames == 12240);
    }

    TEST_CASE("mix_groups - set_group_paused freezes the cursors of its voices and renders silence") {
        testing::log_capture logs = {};
        audio_engine engine(testing::null_settings());
        null_backend &backend = *engine.null_backend_instance();
        const core::result<group_id> music = engine.create_group(named("Music"));
        CONJURE_REQUIRE_OK(music);
        play_params params = {};
        params.group = music.value();
        params.loop = true;
        params.retain = true;
        const core::result<voice_id> voice = engine.play(testing::make_sine_pcm(440.0, 1.0), params);
        CONJURE_REQUIRE_OK(voice);
        testing::step_frames(engine, 2);
        const u64 cursorBefore = engine.voice(voice.value())->cursorFrames;
        CHECK(cursorBefore > 0);

        engine.set_group_paused(music.value(), true);
        CHECK(engine.group(music.value())->paused);
        CHECK(engine.group(music.value())->effectivePaused);
        CHECK_FALSE(engine.group(MASTER_GROUP)->effectivePaused);
        backend.set_capture_frames(1600);
        testing::step_frames(engine, 3);
        CHECK(engine.voice(voice.value())->cursorFrames == cursorBefore + 240);
        CHECK(testing::peak_of(backend.captured()) == doctest::Approx(0.0));
        CHECK(engine.is_playing(voice.value()));

        engine.set_group_paused(music.value(), false);
        CHECK_FALSE(engine.group(music.value())->paused);
        CHECK_FALSE(engine.group(music.value())->effectivePaused);
        testing::step_frames(engine, 2);
        CHECK(engine.voice(voice.value())->cursorFrames > cursorBefore + 240);
        CHECK(testing::peak_of(backend.captured()) > 0.1f);
    }

    TEST_CASE("regression - code sweep F319 pausing a group freezes the voices of its descendant groups") {
        testing::log_capture logs = {};
        audio_engine engine(testing::null_settings());
        null_backend &backend = *engine.null_backend_instance();
        const core::result<group_id> music = engine.create_group(named("Music"));
        CONJURE_REQUIRE_OK(music);
        const core::result<group_id> inner = engine.create_group(named("Inner", music.value()));
        CONJURE_REQUIRE_OK(inner);
        const core::result<group_id> deepest = engine.create_group(named("Deepest", inner.value()));
        CONJURE_REQUIRE_OK(deepest);
        const core::result<group_id> sibling = engine.create_group(named("Sibling"));
        CONJURE_REQUIRE_OK(sibling);
        const voice_id innerVoice = play_loop_in(engine, inner.value());
        const voice_id deepestVoice = play_loop_in(engine, deepest.value());
        testing::step_frames(engine, 2);
        const u64 innerCursor = engine.voice(innerVoice)->cursorFrames;
        const u64 deepestCursor = engine.voice(deepestVoice)->cursorFrames;
        CHECK(innerCursor > 0);
        CHECK(deepestCursor > 0);

        engine.set_group_paused(music.value(), true);
        CHECK(engine.group(music.value())->paused);
        CHECK(engine.group(music.value())->effectivePaused);
        CHECK_FALSE(engine.group(inner.value())->paused);
        CHECK(engine.group(inner.value())->effectivePaused);
        CHECK_FALSE(engine.group(deepest.value())->paused);
        CHECK(engine.group(deepest.value())->effectivePaused);
        CHECK_FALSE(engine.group(sibling.value())->effectivePaused);
        CHECK_FALSE(engine.group(MASTER_GROUP)->effectivePaused);
        // groups() is a cached list of its own, so it has to show the same flags as group(id).
        REQUIRE(engine.groups().size() == 5);
        for (const group_info &group : engine.groups()) {
            CAPTURE(group.id.index);
            const bool isDescendant = group.id == inner.value() || group.id == deepest.value();
            CHECK(group.effectivePaused == (group.id == music.value() || isDescendant));
            CHECK(group.paused == (group.id == music.value()));
        }

        backend.set_capture_frames(1600);
        testing::step_frames(engine, 3);
        CHECK(engine.voice(innerVoice)->cursorFrames == innerCursor + 240);
        CHECK(engine.voice(deepestVoice)->cursorFrames == deepestCursor + 240);
        CHECK(testing::peak_of(backend.captured()) == doctest::Approx(0.0));
        CHECK(engine.is_playing(innerVoice));
        CHECK(engine.is_playing(deepestVoice));

        engine.set_group_paused(music.value(), false);
        CHECK_FALSE(engine.group(inner.value())->effectivePaused);
        CHECK_FALSE(engine.group(deepest.value())->effectivePaused);
        for (const group_info &group : engine.groups()) {
            CAPTURE(group.id.index);
            CHECK_FALSE(group.effectivePaused);
            CHECK_FALSE(group.paused);
        }
        testing::step_frames(engine, 2);
        CHECK(engine.voice(innerVoice)->cursorFrames > innerCursor + 240);
        CHECK(engine.voice(deepestVoice)->cursorFrames > deepestCursor + 240);
        CHECK(testing::peak_of(backend.captured()) > 0.1f);
    }

    TEST_CASE("regression - code sweep F319 pausing MASTER_GROUP freezes the voices of every group") {
        testing::log_capture logs = {};
        audio_engine engine(testing::null_settings());
        null_backend &backend = *engine.null_backend_instance();
        const core::result<group_id> music = engine.create_group(named("Music"));
        CONJURE_REQUIRE_OK(music);
        const core::result<group_id> inner = engine.create_group(named("Inner", music.value()));
        CONJURE_REQUIRE_OK(inner);
        const voice_id masterVoice = play_loop_in(engine, MASTER_GROUP);
        const voice_id musicVoice = play_loop_in(engine, music.value());
        const voice_id innerVoice = play_loop_in(engine, inner.value());
        testing::step_frames(engine, 2);

        engine.set_group_paused(MASTER_GROUP, true);
        CHECK(engine.group(MASTER_GROUP)->paused);
        CHECK(engine.group(MASTER_GROUP)->effectivePaused);
        CHECK(engine.group(music.value())->effectivePaused);
        CHECK(engine.group(inner.value())->effectivePaused);
        // The group flag of master is not the whole-mixer pause of set_paused().
        CHECK_FALSE(engine.is_paused());

        testing::step_frames(engine, 1);
        backend.set_capture_frames(1600);
        CHECK_FALSE(advances(engine, masterVoice));
        CHECK_FALSE(advances(engine, musicVoice));
        CHECK_FALSE(advances(engine, innerVoice));
        CHECK(testing::peak_of(backend.captured()) == doctest::Approx(0.0));

        engine.set_group_paused(MASTER_GROUP, false);
        CHECK_FALSE(engine.group(inner.value())->effectivePaused);
        CHECK(advances(engine, masterVoice));
        CHECK(advances(engine, musicVoice));
        CHECK(advances(engine, innerVoice));
    }

    TEST_CASE("regression - code sweep F319 a group created under a paused group starts frozen") {
        testing::log_capture logs = {};
        audio_engine engine(testing::null_settings());
        null_backend &backend = *engine.null_backend_instance();
        const core::result<group_id> music = engine.create_group(named("Music"));
        CONJURE_REQUIRE_OK(music);
        engine.set_group_paused(music.value(), true);

        const core::result<group_id> inner = engine.create_group(named("Inner", music.value()));
        CONJURE_REQUIRE_OK(inner);
        group_desc byName = {};
        byName.name = core::string_id("Named");
        byName.parentName = core::string_id("Inner");
        const core::result<group_id> viaName = engine.create_group(byName);
        CONJURE_REQUIRE_OK(viaName);
        CHECK_FALSE(engine.group(inner.value())->paused);
        CHECK(engine.group(inner.value())->effectivePaused);
        CHECK_FALSE(engine.group(viaName.value())->paused);
        CHECK(engine.group(viaName.value())->effectivePaused);

        const voice_id innerVoice = play_loop_in(engine, inner.value());
        const voice_id namedVoice = play_loop_in(engine, viaName.value());
        backend.set_capture_frames(1600);
        testing::step_frames(engine, 3);
        CHECK(engine.voice(innerVoice)->cursorFrames == 0);
        CHECK(engine.voice(namedVoice)->cursorFrames == 0);
        CHECK(testing::peak_of(backend.captured()) == doctest::Approx(0.0));
        CHECK(engine.is_playing(innerVoice));

        engine.set_group_paused(music.value(), false);
        CHECK_FALSE(engine.group(inner.value())->effectivePaused);
        CHECK_FALSE(engine.group(viaName.value())->effectivePaused);
        CHECK(advances(engine, innerVoice));
        CHECK(advances(engine, namedVoice));
    }

    TEST_CASE("regression - code sweep F319 remove_group lifts the pause its children inherited from it") {
        testing::log_capture logs = {};
        audio_engine engine(testing::null_settings());
        const core::result<group_id> music = engine.create_group(named("Music"));
        CONJURE_REQUIRE_OK(music);
        const core::result<group_id> inner = engine.create_group(named("Inner", music.value()));
        CONJURE_REQUIRE_OK(inner);
        // A third level: the removal has to release the whole reparented subtree, not only the direct children.
        const core::result<group_id> deepest = engine.create_group(named("Deepest", inner.value()));
        CONJURE_REQUIRE_OK(deepest);
        const voice_id musicVoice = play_loop_in(engine, music.value());
        const voice_id innerVoice = play_loop_in(engine, inner.value());
        const voice_id deepestVoice = play_loop_in(engine, deepest.value());
        testing::step_frames(engine, 2);
        engine.set_group_paused(music.value(), true);
        testing::step_frames(engine, 1);
        CHECK(engine.group(deepest.value())->effectivePaused);
        CHECK_FALSE(advances(engine, musicVoice));
        CHECK_FALSE(advances(engine, innerVoice));
        CHECK_FALSE(advances(engine, deepestVoice));

        CONJURE_REQUIRE_OK(engine.remove_group(music.value()));
        CHECK(engine.group(inner.value())->parent == MASTER_GROUP);
        CHECK_FALSE(engine.group(inner.value())->paused);
        CHECK_FALSE(engine.group(inner.value())->effectivePaused);
        CHECK(engine.group(deepest.value())->parent == inner.value());
        CHECK_FALSE(engine.group(deepest.value())->paused);
        CHECK_FALSE(engine.group(deepest.value())->effectivePaused);
        CHECK(engine.voice(musicVoice)->group == MASTER_GROUP);
        CHECK(advances(engine, musicVoice));
        CHECK(advances(engine, innerVoice));
        CHECK(advances(engine, deepestVoice));
    }

    TEST_CASE("mix_groups - remove_group keeps the pause of a remaining ancestor and a child's own pause") {
        testing::log_capture logs = {};
        audio_engine engine(testing::null_settings());
        const core::result<group_id> top = engine.create_group(named("Top"));
        CONJURE_REQUIRE_OK(top);
        const core::result<group_id> middle = engine.create_group(named("Middle", top.value()));
        CONJURE_REQUIRE_OK(middle);
        const core::result<group_id> inner = engine.create_group(named("Inner", middle.value()));
        CONJURE_REQUIRE_OK(inner);
        const voice_id middleVoice = play_loop_in(engine, middle.value());
        const voice_id innerVoice = play_loop_in(engine, inner.value());
        testing::step_frames(engine, 2);

        SUBCASE("the grandparent is paused: children and moved voices stay frozen") {
            engine.set_group_paused(top.value(), true);
            CONJURE_REQUIRE_OK(engine.remove_group(middle.value()));
            CHECK(engine.group(inner.value())->parent == top.value());
            CHECK_FALSE(engine.group(inner.value())->paused);
            CHECK(engine.group(inner.value())->effectivePaused);
            CHECK(engine.voice(middleVoice)->group == top.value());
            testing::step_frames(engine, 1);
            CHECK_FALSE(advances(engine, middleVoice));
            CHECK_FALSE(advances(engine, innerVoice));

            engine.set_group_paused(top.value(), false);
            CHECK_FALSE(engine.group(inner.value())->effectivePaused);
            CHECK(advances(engine, middleVoice));
            CHECK(advances(engine, innerVoice));
        }
        SUBCASE("the child is paused itself: it stays frozen, the moved voices play") {
            engine.set_group_paused(middle.value(), true);
            engine.set_group_paused(inner.value(), true);
            CONJURE_REQUIRE_OK(engine.remove_group(middle.value()));
            CHECK(engine.group(inner.value())->paused);
            CHECK(engine.group(inner.value())->effectivePaused);
            testing::step_frames(engine, 1);
            CHECK(advances(engine, middleVoice));
            CHECK_FALSE(advances(engine, innerVoice));

            engine.set_group_paused(inner.value(), false);
            CHECK(advances(engine, innerVoice));
        }
    }

    TEST_CASE("mix_groups - a group plays again only once neither it nor an ancestor is paused") {
        testing::log_capture logs = {};
        audio_engine engine(testing::null_settings());
        const core::result<group_id> music = engine.create_group(named("Music"));
        CONJURE_REQUIRE_OK(music);
        const core::result<group_id> inner = engine.create_group(named("Inner", music.value()));
        CONJURE_REQUIRE_OK(inner);
        const voice_id voice = play_loop_in(engine, inner.value());
        testing::step_frames(engine, 2);

        engine.set_group_paused(inner.value(), true);
        engine.set_group_paused(music.value(), true);
        testing::step_frames(engine, 1);
        CHECK_FALSE(advances(engine, voice));

        // Releasing the parent leaves the child's own pause in force.
        engine.set_group_paused(music.value(), false);
        CHECK(engine.group(inner.value())->paused);
        CHECK(engine.group(inner.value())->effectivePaused);
        CHECK_FALSE(engine.group(music.value())->effectivePaused);
        testing::step_frames(engine, 1);
        CHECK_FALSE(advances(engine, voice));

        // Releasing the child under a paused parent clears its own flag only.
        engine.set_group_paused(music.value(), true);
        engine.set_group_paused(inner.value(), false);
        CHECK_FALSE(engine.group(inner.value())->paused);
        CHECK(engine.group(inner.value())->effectivePaused);
        testing::step_frames(engine, 1);
        CHECK_FALSE(advances(engine, voice));

        engine.set_group_paused(music.value(), false);
        CHECK_FALSE(engine.group(inner.value())->effectivePaused);
        CHECK(advances(engine, voice));
    }

    TEST_CASE("regression - #216 a spilled subtree pause or resume reaches every group on the same block") {
        testing::log_capture logs = {};
        audio_engine engine(testing::null_settings());
        null_backend &backend = CONJURE_REQUIRE_NOT_NULL(engine.null_backend_instance());
        const auto music = engine.create_group(named("Music"));
        CONJURE_REQUIRE_OK(music);
        const auto branch = engine.create_group(named("Branch", music.value()));
        CONJURE_REQUIRE_OK(branch);
        const auto held = engine.create_group(named("Held", branch.value()));
        CONJURE_REQUIRE_OK(held);
        const voice_id outside = play_loop_in(engine, MASTER_GROUP);
        const voice_id heldVoice = play_loop_in(engine, held.value());
        std::vector<voice_id> moving = {play_loop_in(engine, music.value()), play_loop_in(engine, branch.value())};
        for (u32 index = 4; index < MAX_GROUPS; ++index) {
            const group_id parent = index % 2 == 0 ? music.value() : branch.value();
            const auto child = engine.create_group(named("Stem" + std::to_string(index), parent));
            CONJURE_REQUIRE_OK(child);
            moving.push_back(play_loop_in(engine, child.value()));
        }

        bool resume = false;
        SUBCASE("pause") {}
        SUBCASE("resume") {
            resume = true;
        }
        backend.render_frames(MIX_BLOCK_FRAMES);
        engine.set_group_paused(held.value(), true);
        if (resume) {
            engine.set_group_paused(music.value(), true);
        }
        backend.render_frames(MIX_BLOCK_FRAMES);
        constexpr u64 FADE_FRAMES = 240;   // 5 ms at 48 kHz
        const u64 frozen = MIX_BLOCK_FRAMES + FADE_FRAMES;
        const auto check = [&](u64 expected, u64 blocks) {
            CAPTURE(blocks);
            for (const voice_id voice : moving) {
                CAPTURE(voice.key.index);
                CHECK(engine.voice(voice)->cursorFrames == expected);
            }
            CHECK(engine.voice(heldVoice)->cursorFrames == frozen);
            CHECK(engine.voice(outside)->cursorFrames == blocks * MIX_BLOCK_FRAMES);
        };
        check(resume ? frozen : 2 * MIX_BLOCK_FRAMES, 2);

        // Leave room for just the parent and one child. Render twice before update can deliver
        // the rest, as when a real callback interrupts the producer and then finds an empty ring.
        const u64 spilled = engine.stats().commandsSpilled;
        for (u32 index = 0; index < COMMAND_RING_CAPACITY - 2; ++index) {
            engine.set_loop(outside, true);
        }
        engine.set_group_paused(music.value(), !resume);
        REQUIRE(engine.stats().commandsSpilled == spilled + moving.size() - 2);
        CHECK(engine.group(branch.value())->effectivePaused == !resume);
        CHECK(engine.group(held.value())->effectivePaused);
        backend.render_frames(MIX_BLOCK_FRAMES);
        check(resume ? frozen : 3 * MIX_BLOCK_FRAMES, 3);
        backend.render_frames(MIX_BLOCK_FRAMES);
        check(resume ? frozen : 4 * MIX_BLOCK_FRAMES, 4);

        // The first block with the complete change starts every fade. The next proves that all
        // affected cursors held at the same sample or continued together past the fade.
        engine.update(0.0f);
        const u64 stopped = 4 * MIX_BLOCK_FRAMES + FADE_FRAMES;
        backend.render_frames(MIX_BLOCK_FRAMES);
        check(resume ? frozen + MIX_BLOCK_FRAMES : stopped, 5);
        backend.render_frames(MIX_BLOCK_FRAMES);
        check(resume ? frozen + 2 * MIX_BLOCK_FRAMES : stopped, 6);
        engine.end_frame();
    }

    TEST_CASE("mix_groups - set_group_paused sends one command per group whose effective flag changes") {
        testing::log_capture logs = {};
        audio_engine engine(testing::null_settings());
        const core::result<group_id> music = engine.create_group(named("Music"));
        CONJURE_REQUIRE_OK(music);
        const core::result<group_id> first = engine.create_group(named("First", music.value()));
        CONJURE_REQUIRE_OK(first);
        const core::result<group_id> second = engine.create_group(named("Second", music.value()));
        CONJURE_REQUIRE_OK(second);
        CONJURE_REQUIRE_OK(engine.create_group(named("Unrelated")));

        u64 sent = engine.stats().commandsSent;
        engine.set_group_paused(music.value(), true);
        CHECK(engine.stats().commandsSent == sent + 3);

        // An unchanged flag sends nothing.
        sent = engine.stats().commandsSent;
        engine.set_group_paused(music.value(), true);
        CHECK(engine.stats().commandsSent == sent);

        // A child paused under a paused parent changes its own flag, not what the mixer plays.
        engine.set_group_paused(first.value(), true);
        CHECK(engine.stats().commandsSent == sent);
        CHECK(engine.group(first.value())->paused);

        // Releasing the parent releases the parent and the child that holds no pause of its own.
        engine.set_group_paused(music.value(), false);
        CHECK(engine.stats().commandsSent == sent + 2);
        CHECK(engine.group(first.value())->effectivePaused);
        CHECK_FALSE(engine.group(second.value())->effectivePaused);

        // A leaf changes alone.
        sent = engine.stats().commandsSent;
        engine.set_group_paused(second.value(), true);
        CHECK(engine.stats().commandsSent == sent + 1);
    }

    TEST_CASE("mix_groups - set_group_paused with a stale or null id changes no group") {
        testing::log_capture logs = {};
        audio_engine engine(testing::null_settings());
        const core::result<group_id> music = engine.create_group(named("Music"));
        CONJURE_REQUIRE_OK(music);
        const core::result<group_id> inner = engine.create_group(named("Inner", music.value()));
        CONJURE_REQUIRE_OK(inner);
        CONJURE_REQUIRE_OK(engine.remove_group(music.value()));

        // While the slot is free, the stale id addresses nothing.
        u64 sent = engine.stats().commandsSent;
        engine.set_group_paused(music.value(), true);
        engine.set_group_paused(group_id{}, true);
        CHECK(engine.stats().commandsSent == sent);

        // Once the slot has a new occupant, only the generation tells the stale id from the live one.
        const core::result<group_id> reused = engine.create_group(named("Reused"));
        CONJURE_REQUIRE_OK(reused);
        REQUIRE(reused.value().index == music.value().index);
        REQUIRE(reused.value().generation != music.value().generation);
        const core::result<group_id> reusedChild = engine.create_group(named("ReusedChild", reused.value()));
        CONJURE_REQUIRE_OK(reusedChild);

        sent = engine.stats().commandsSent;
        engine.set_group_paused(music.value(), true);
        engine.set_group_paused(group_id{}, true);
        CHECK(engine.stats().commandsSent == sent);
        CHECK_FALSE(engine.group(reused.value())->paused);
        CHECK_FALSE(engine.group(reused.value())->effectivePaused);
        CHECK_FALSE(engine.group(reusedChild.value())->paused);
        CHECK_FALSE(engine.group(reusedChild.value())->effectivePaused);
        for (const group_info &group : engine.groups()) {
            CAPTURE(group.id.index);
            CHECK_FALSE(group.paused);
            CHECK_FALSE(group.effectivePaused);
        }
    }

    TEST_CASE("mix_groups - the slot of a removed paused group is reused unpaused") {
        testing::log_capture logs = {};
        audio_engine engine(testing::null_settings());
        const core::result<group_id> music = engine.create_group(named("Music"));
        CONJURE_REQUIRE_OK(music);
        engine.set_group_paused(music.value(), true);
        testing::step_frames(engine, 1);
        CONJURE_REQUIRE_OK(engine.remove_group(music.value()));

        const core::result<group_id> reused = engine.create_group(named("Reused"));
        CONJURE_REQUIRE_OK(reused);
        REQUIRE(reused.value().index == music.value().index);
        CHECK_FALSE(engine.group(reused.value())->paused);
        CHECK_FALSE(engine.group(reused.value())->effectivePaused);
        const voice_id voice = play_loop_in(engine, reused.value());
        testing::step_frames(engine, 1);
        CHECK(advances(engine, voice));
    }

    TEST_CASE("mix_groups - pausing the top of the deepest chain reaches the last group") {
        testing::log_capture logs = {};
        audio_engine engine(testing::null_settings());
        std::vector<group_id> chain = {};
        group_id parent = MASTER_GROUP;
        for (u32 depth = 1; depth <= MAX_GROUP_DEPTH; ++depth) {
            CAPTURE(depth);
            const core::result<group_id> created = engine.create_group(named("depth" + std::to_string(depth), parent));
            CONJURE_REQUIRE_OK(created);
            chain.push_back(created.value());
            parent = created.value();
        }
        const voice_id voice = play_loop_in(engine, chain.back());
        testing::step_frames(engine, 2);

        const u64 sent = engine.stats().commandsSent;
        engine.set_group_paused(chain.front(), true);
        CHECK(engine.stats().commandsSent == sent + MAX_GROUP_DEPTH);
        for (const group_id id : chain) {
            CAPTURE(id.index);
            CHECK(engine.group(id)->effectivePaused);
            CHECK(engine.group(id)->paused == (id == chain.front()));
        }
        testing::step_frames(engine, 1);
        CHECK_FALSE(advances(engine, voice));

        engine.set_group_paused(chain.front(), false);
        for (const group_id id : chain) {
            CAPTURE(id.index);
            CHECK_FALSE(engine.group(id)->effectivePaused);
        }
        CHECK(advances(engine, voice));
    }

    TEST_CASE("mix_groups - a voice moved between groups follows the pause of the group it is in") {
        testing::log_capture logs = {};
        audio_engine engine(testing::null_settings());
        const core::result<group_id> music = engine.create_group(named("Music"));
        CONJURE_REQUIRE_OK(music);
        const core::result<group_id> inner = engine.create_group(named("Inner", music.value()));
        CONJURE_REQUIRE_OK(inner);
        const core::result<group_id> effects = engine.create_group(named("Effects"));
        CONJURE_REQUIRE_OK(effects);
        const voice_id voice = play_loop_in(engine, effects.value());
        testing::step_frames(engine, 2);
        engine.set_group_paused(music.value(), true);
        CHECK(advances(engine, voice));

        engine.set_group(voice, inner.value());
        testing::step_frames(engine, 1);
        CHECK_FALSE(advances(engine, voice));

        engine.set_group(voice, effects.value());
        testing::step_frames(engine, 1);
        CHECK(advances(engine, voice));
    }

    TEST_CASE("mix_groups - stop under a paused ancestor group ends the voice at once without a fade") {
        testing::log_capture logs = {};
        audio_engine engine(testing::null_settings());
        null_backend &backend = *engine.null_backend_instance();
        const core::result<group_id> music = engine.create_group(named("Music"));
        CONJURE_REQUIRE_OK(music);
        const core::result<group_id> inner = engine.create_group(named("Inner", music.value()));
        CONJURE_REQUIRE_OK(inner);
        const voice_id voice = play_loop_in(engine, inner.value());
        testing::step_frames(engine, 2);
        engine.set_group_paused(music.value(), true);
        testing::step_frames(engine, 1);

        backend.set_capture_frames(2 * testing::FRAME_FRAMES);
        engine.stop(voice, 1.0f);
        testing::step_frames(engine, 2);
        CHECK_FALSE(engine.is_playing(voice));
        CHECK(engine.voice(voice)->state == voice_state::STOPPED);
        CHECK(testing::peak_of(backend.captured()) == doctest::Approx(0.0));
    }

    TEST_CASE("mix_groups - null_backend_stats reports the own and the effective paused flag of each group") {
        testing::log_capture logs = {};
        audio_engine engine(testing::null_settings());
        const core::result<group_id> music = engine.create_group(named("Music"));
        CONJURE_REQUIRE_OK(music);
        const core::result<group_id> inner = engine.create_group(named("Inner", music.value()));
        CONJURE_REQUIRE_OK(inner);
        engine.set_group_paused(music.value(), true);
        engine.update(testing::FRAME_SECONDS);

        const std::optional<null_group_stats> musicStats = group_stats(engine, music.value());
        REQUIRE(musicStats.has_value());
        CHECK(musicStats->paused);
        CHECK(musicStats->effectivePaused);
        const std::optional<null_group_stats> innerStats = group_stats(engine, inner.value());
        REQUIRE(innerStats.has_value());
        CHECK_FALSE(innerStats->paused);
        CHECK(innerStats->effectivePaused);
        const std::optional<null_group_stats> masterStats = group_stats(engine, MASTER_GROUP);
        REQUIRE(masterStats.has_value());
        CHECK_FALSE(masterStats->paused);
        CHECK_FALSE(masterStats->effectivePaused);
    }

    TEST_CASE("mix_groups - groups declared in settings are created with their named parents") {
        testing::log_capture logs = {};
        audio_settings settings = testing::null_settings();
        group_desc child = {};
        child.name = core::string_id("Child");
        child.parentName = core::string_id("Parent");
        child.gain = 0.5f;
        group_desc parent = {};
        parent.name = core::string_id("Parent");
        parent.gain = 0.5f;
        settings.groups = {child, parent};   // Child listed first: creation order follows the tree.
        settings.masterGain = 0.5f;
        CONJURE_REQUIRE_OK(settings.validate());

        audio_engine engine(settings);
        CHECK(engine.last_backend_error() == nullptr);
        CHECK(engine.groups().size() == 3);
        const group_id childId = engine.find_group("Child"_sid);
        REQUIRE(childId.is_valid());
        CHECK(engine.group(childId)->parent == engine.find_group("Parent"_sid));
        CHECK(engine.group(childId)->effectiveGain == doctest::Approx(0.125));
        CHECK(engine.group(MASTER_GROUP)->gain == doctest::Approx(0.5));
    }

    /*-----------------------------------------------------------------------*/
    // Gain ramps (code sweep F320)

    TEST_CASE("regression - code sweep F320 set_group_gain and set_master_gain reach a playing voice without a step") {
        // Sound cannot be judged by ear here: the proof is on the mixed samples. No two neighbouring samples
        // may differ by more than the 5 ms ramp allows (240 frames at 48 kHz).
        testing::log_capture logs = {};
        audio_engine engine(testing::null_settings());
        null_backend &backend = *engine.null_backend_instance();
        const core::result<group_id> music = engine.create_group(named("Music"));
        CONJURE_REQUIRE_OK(music);
        const core::result<group_id> inner = engine.create_group(named("Inner", music.value()));
        CONJURE_REQUIRE_OK(inner);

        bool streamed = false;
        SUBCASE("a voice played from memory") {}
        SUBCASE("a streamed voice") {
            streamed = true;
        }
        static_cast<void>(play_held_in(engine, inner.value(), streamed));
        testing::step_frames(engine, 2);

        backend.set_capture_frames(4 * testing::FRAME_FRAMES);
        testing::step_frames(engine, 1);   // one frame at the old gain, so the capture spans the change
        engine.set_group_gain(music.value(), 0.25f);   // the parent of the voice's group
        testing::step_frames(engine, 1);
        engine.set_master_gain(0.5f);
        testing::step_frames(engine, 2);
        const std::span<const f32> heard = backend.captured();
        REQUIRE(heard.size() == static_cast<usize>(4) * testing::FRAME_FRAMES * MIX_CHANNELS);

        const f32 slope = HELD_AMPLITUDE * 0.75f / 240.0f;
        CHECK(testing::largest_step(heard, 2, 0) <= slope + 1.0e-5f);
        CHECK(testing::largest_step(heard, 2, 1) <= slope + 1.0e-5f);
        CHECK(heard[2 * 799] == doctest::Approx(HELD_AMPLITUDE).epsilon(1.0e-4));
        CHECK(heard[2 * 800] == doctest::Approx(HELD_LEVEL * (1.0 - 0.75 / 240.0)).epsilon(1.0e-4));
        CHECK(heard[2 * (800 + 239)] == doctest::Approx(HELD_LEVEL * 0.25).epsilon(1.0e-4));
        CHECK(heard[2 * 1599] == doctest::Approx(HELD_LEVEL * 0.25).epsilon(1.0e-4));
        CHECK(heard[2 * (1600 + 239)] == doctest::Approx(HELD_LEVEL * 0.125).epsilon(1.0e-4));
        CHECK(heard[heard.size() - 1] == doctest::Approx(HELD_LEVEL * 0.125).epsilon(1.0e-4));
    }

    TEST_CASE("regression - code sweep F320 remove_group ramps the gain its child groups inherit") {
        testing::log_capture logs = {};
        audio_engine engine(testing::null_settings());
        null_backend &backend = *engine.null_backend_instance();
        const core::result<group_id> music = engine.create_group(named("Music", MASTER_GROUP, 0.25f));
        CONJURE_REQUIRE_OK(music);
        const core::result<group_id> inner = engine.create_group(named("Inner", music.value()));
        CONJURE_REQUIRE_OK(inner);
        static_cast<void>(play_held_in(engine, inner.value(), false));
        testing::step_frames(engine, 2);

        backend.set_capture_frames(3 * testing::FRAME_FRAMES);
        testing::step_frames(engine, 1);   // one frame at the old gain, so the capture spans the change
        CONJURE_REQUIRE_OK(engine.remove_group(music.value()));   // Inner now hangs under the master: 0.25 -> 1
        testing::step_frames(engine, 2);
        const std::span<const f32> heard = backend.captured();
        REQUIRE(heard.size() == static_cast<usize>(3) * testing::FRAME_FRAMES * MIX_CHANNELS);
        const f32 slope = HELD_AMPLITUDE * 0.75f / 240.0f;
        CHECK(testing::largest_step(heard, 2, 0) <= slope + 1.0e-5f);
        CHECK(heard[2 * 799] == doctest::Approx(HELD_LEVEL * 0.25).epsilon(1.0e-4));
        CHECK(heard[2 * 800] == doctest::Approx(HELD_LEVEL * (0.25 + 0.75 / 240.0)).epsilon(1.0e-4));
        CHECK(heard[heard.size() - 1] == doctest::Approx(HELD_AMPLITUDE).epsilon(1.0e-4));
    }

    TEST_CASE("mix_groups - a voice starts at the gain its group has, however lately that gain was set") {
        // The ramp is for sound that is playing. Gains that are set before the first voice of a group sounds
        // (settings at start-up, a new group, a saved volume and then the music) apply at once.
        testing::log_capture logs = {};
        audio_settings settings = testing::null_settings();
        f32 expected = HELD_AMPLITUDE;
        group_id group = MASTER_GROUP;

        SUBCASE("the master gain of the settings") {
            settings.masterGain = 0.5f;
            expected = HELD_AMPLITUDE * 0.5f;
        }
        audio_engine engine(settings);
        null_backend &backend = *engine.null_backend_instance();

        SUBCASE("a group created with a gain") {
            const core::result<group_id> music = engine.create_group(named("Music", MASTER_GROUP, 0.25f));
            CONJURE_REQUIRE_OK(music);
            group = music.value();
            expected = HELD_AMPLITUDE * 0.25f;
        }

        SUBCASE("a gain set in the frame the voice is played") {
            const core::result<group_id> music = engine.create_group(named("Music"));
            CONJURE_REQUIRE_OK(music);
            group = music.value();
            engine.set_group_gain(group, 0.25f);
            expected = HELD_AMPLITUDE * 0.25f;
        }

        SUBCASE("a group that reuses a louder one's slot and is turned down in the same frame") {
            const core::result<group_id> old = engine.create_group(named("Old", MASTER_GROUP, 2.0f));
            CONJURE_REQUIRE_OK(old);
            play_params quiet = {};
            quiet.group = old.value();
            quiet.volume = 0.0f;
            quiet.retain = true;
            CONJURE_REQUIRE_OK(engine.play(testing::make_pcm(held_spec()), quiet));
            testing::step_frames(engine, 2);
            CONJURE_REQUIRE_OK(engine.remove_group(old.value()));
            const core::result<group_id> fresh = engine.create_group(named("Fresh", MASTER_GROUP, 0.5f));
            CONJURE_REQUIRE_OK(fresh);
            REQUIRE(fresh.value().index == old.value().index);
            group = fresh.value();
            engine.set_group_gain(group, 0.25f);
            expected = HELD_AMPLITUDE * 0.25f;
        }

        SUBCASE("a group that reuses the slot of a removed one, while another voice plays") {
            const core::result<group_id> old = engine.create_group(named("Old", MASTER_GROUP, 0.25f));
            CONJURE_REQUIRE_OK(old);
            play_params quiet = {};
            quiet.group = old.value();
            quiet.volume = 0.0f;
            quiet.retain = true;
            CONJURE_REQUIRE_OK(engine.play(testing::make_pcm(held_spec()), quiet));
            testing::step_frames(engine, 2);   // a voice of the old group is being mixed
            CONJURE_REQUIRE_OK(engine.remove_group(old.value()));
            const core::result<group_id> fresh = engine.create_group(named("Fresh"));
            CONJURE_REQUIRE_OK(fresh);
            REQUIRE(fresh.value().index == old.value().index);
            group = fresh.value();
        }

        backend.set_capture_frames(testing::FRAME_FRAMES);
        static_cast<void>(play_held_in(engine, group, false));
        testing::step_frames(engine, 1);
        const std::span<const f32> heard = backend.captured();
        REQUIRE(heard.size() == static_cast<usize>(testing::FRAME_FRAMES) * MIX_CHANNELS);
        CHECK(heard[0] == doctest::Approx(expected).epsilon(1.0e-4));
        CHECK(heard[heard.size() - 1] == doctest::Approx(expected).epsilon(1.0e-4));
    }
}
