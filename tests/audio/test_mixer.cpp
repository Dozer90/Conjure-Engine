#include "conjure/testing/doctest.h"

#include "conjure/testing/allocation_scope.h"

#include "wav_builder.h"

#include "audio/commands.h"
#include "audio/mixer.h"
#include "conjure/audio/clip.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <vector>

// Private-header test of the hot path (docs/design/12_audio.md 9 step 4 allows it for the mixer).

using namespace conjure;
using namespace conjure::audio;

namespace {
    voice_command play_command(const pcm_buffer &pcm, u32 slot, u32 generation, f32 gain = 1.0f, f32 pan = 0.0f) {
        voice_command command = {};
        command.kind = command_kind::PLAY;
        command.voiceIndex = slot;
        command.generation = generation;
        command.payload.play.pcm = &pcm;
        command.payload.play.gain = gain;
        command.payload.play.pan = pan;
        command.payload.play.step = 1.0;
        command.payload.play.channels = pcm.format().channels;
        return command;
    }

    voice_command simple_command(command_kind kind, u32 slot, u32 generation) {
        voice_command command = {};
        command.kind = kind;
        command.voiceIndex = slot;
        command.generation = generation;
        return command;
    }

    std::vector<f32> render(mixer &mix, u32 frames) {
        std::vector<f32> out(static_cast<usize>(frames) * MIX_CHANNELS, 0.0f);
        mix.render(out.data(), frames);
        return out;
    }

    std::vector<voice_event> drain(mixer &mix) {
        std::vector<voice_event> events = {};
        voice_event event = {};
        while (mix.events().try_pop(event)) {
            events.push_back(event);
        }
        return events;
    }

    /// <summary>
    /// A stereo clip that holds +1 for its first half second, so the mix shows the gain itself.
    /// </summary>
    std::shared_ptr<const pcm_buffer> constant_pcm() {
        testing::wav_spec spec = {};
        spec.shape = testing::wave_shape::SQUARE;
        spec.frequency = 1.0;
        spec.amplitude = 1.0f;
        spec.channels = 2;
        return testing::make_pcm(spec);
    }

    voice_command group_gain_command(u8 groupIndex, f32 gain, u32 fadeFrames) {
        voice_command command = {};
        command.kind = command_kind::SET_GROUP_GAIN;
        command.groupIndex = groupIndex;
        command.payload.scalar = gain;
        command.fadeFrames = fadeFrames;
        return command;
    }

    usize count_events(const std::vector<voice_event> &events, event_kind kind) {
        return static_cast<usize>(std::count_if(events.begin(), events.end(), [kind](const voice_event &event) {
            return event.kind == kind;
        }));
    }
}

TEST_SUITE("audio/mixer") {

    TEST_CASE("mixer - a fresh mixer renders silence and counts calls") {
        mixer mix(48000);
        const std::vector<f32> out = render(mix, 1000);
        CHECK(testing::peak_of(out) == doctest::Approx(0.0));
        CHECK(mix.render_calls() == 1);
        CHECK(mix.frames_rendered() == 1000);
        CHECK(mix.active_voices() == 0);
        CHECK(mix.slot_state(0) == voice_state::FREE);
        CHECK(mix.group_gain(0) == doctest::Approx(1.0));
        CHECK_FALSE(mix.master_paused());
    }

    TEST_CASE("mixer - gain ramps are bounded: no step exceeds the ramp slope") {
        mixer mix(48000);
        const std::shared_ptr<const pcm_buffer> pcm = testing::make_pcm([] {
            testing::wav_spec spec = {};
            spec.shape = testing::wave_shape::SQUARE;
            spec.frequency = 1.0;   // Constant +amplitude for the first half second.
            spec.amplitude = 1.0f;
            spec.channels = 2;
            return spec;
        }());
        REQUIRE(mix.commands().try_push(play_command(*pcm, 0, 1, 1.0f)));
        static_cast<void>(render(mix, 256));

        voice_command setGain = simple_command(command_kind::SET_GAIN, 0, 1);
        setGain.payload.scalar = 0.0f;
        setGain.fadeFrames = 240;
        REQUIRE(mix.commands().try_push(setGain));
        const std::vector<f32> out = render(mix, 512);
        CHECK(testing::largest_step(out, 2, 0) <= 1.0f / 240.0f + 1.0e-5f);
        CHECK(out[0] == doctest::Approx(1.0 - 1.0 / 240.0).epsilon(1.0e-4));
        CHECK(out[2 * 300] == doctest::Approx(0.0));
        CHECK(mix.slot(0).gainCurrent == doctest::Approx(0.0));
        CHECK(mix.slot_state(0) == voice_state::PLAYING);
    }

    TEST_CASE("mixer - linear interpolation at fractional cursors matches a reference") {
        mixer mix(48000);
        audio_format format = {};
        format.channels = 1;
        std::vector<f32> ramp(1000, 0.0f);
        for (usize index = 0; index < ramp.size(); ++index) {
            ramp[index] = static_cast<f32>(index) * 0.001f;
        }
        const pcm_buffer pcm(format, ramp);
        voice_command play = play_command(pcm, 3, 7, 1.0f, 0.0f);
        play.payload.play.step = 0.25;
        REQUIRE(mix.commands().try_push(play));
        const std::vector<f32> out = render(mix, 100);
        const f32 centre = std::cos(0.25f * 3.14159265f);   // constant power at pan 0
        for (u32 frame = 0; frame < 100; ++frame) {
            CAPTURE(frame);
            const f32 expected = static_cast<f32>(frame) * 0.25f * 0.001f * centre;
            CHECK(out[frame * 2] == doctest::Approx(static_cast<f64>(expected)).epsilon(1.0e-4));
            CHECK(out[frame * 2 + 1] == doctest::Approx(static_cast<f64>(expected)).epsilon(1.0e-4));
        }
        CHECK(mix.slot_cursor(3) == 25);
    }

    TEST_CASE("mixer - a stereo voice played flat keeps unity at centre and a spatial one downmixes") {
        mixer mix(48000);
        audio_format format = {};
        format.channels = 2;
        std::vector<f32> samples(2000, 0.0f);
        for (usize frame = 0; frame < 1000; ++frame) {
            samples[frame * 2] = 0.8f;
            samples[frame * 2 + 1] = 0.2f;
        }
        const pcm_buffer pcm(format, samples);
        // Gains of 0.25 keep the sum of the three voices below the output clamp.
        REQUIRE(mix.commands().try_push(play_command(pcm, 0, 1, 0.25f)));
        voice_command downmixed = play_command(pcm, 1, 1, 0.25f);
        downmixed.payload.play.downmix = true;
        REQUIRE(mix.commands().try_push(downmixed));
        voice_command balanced = play_command(pcm, 2, 1, 0.25f, 0.5f);
        REQUIRE(mix.commands().try_push(balanced));

        const std::vector<f32> out = render(mix, 10);
        const f32 centre = std::cos(0.25f * 3.14159265f);
        // Slot 0: 0.8 / 0.2 untouched; slot 1: mono 0.5 * constant power; slot 2: left 0.8 * 0.5, right 0.2.
        const f32 expectedLeft = 0.25f * (0.8f + 0.5f * centre + 0.4f);
        const f32 expectedRight = 0.25f * (0.2f + 0.5f * centre + 0.2f);
        CHECK(out[0] == doctest::Approx(static_cast<f64>(expectedLeft)).epsilon(1.0e-4));
        CHECK(out[1] == doctest::Approx(static_cast<f64>(expectedRight)).epsilon(1.0e-4));
        CHECK(mix.active_voices() == 3);
    }

    TEST_CASE("mixer - the output is hard-clamped to [-1, 1]") {
        mixer mix(48000);
        const std::shared_ptr<const pcm_buffer> loud = testing::make_pcm([] {
            testing::wav_spec spec = {};
            spec.shape = testing::wave_shape::SQUARE;
            spec.frequency = 1.0;
            spec.amplitude = 1.0f;
            spec.channels = 2;
            return spec;
        }());
        for (u32 slot = 0; slot < 4; ++slot) {
            REQUIRE(mix.commands().try_push(play_command(*loud, slot, 1, 2.0f)));
        }
        const std::vector<f32> out = render(mix, 64);
        for (const f32 sample : out) {
            CHECK(sample <= 1.0f);
            CHECK(sample >= -1.0f);
        }
        CHECK(testing::peak_of(out) == doctest::Approx(1.0));
    }

    TEST_CASE("regression - #374 a stop during a pause fade ends at silence without a jump or a late pause") {
        mixer mix(48000);
        const auto pcm = constant_pcm();
        REQUIRE(mix.commands().try_push(play_command(*pcm, 0, 1)));
        static_cast<void>(render(mix, 256));
        voice_command pause = simple_command(command_kind::PAUSE, 0, 1);
        pause.fadeFrames = 240;
        REQUIRE(mix.commands().try_push(pause));
        CHECK(render(mix, 60).back() == doctest::Approx(0.75));
        CHECK(mix.slot_state(0) == voice_state::PLAYING);
        voice_command stop = simple_command(command_kind::STOP, 0, 1);
        stop.fadeFrames = 4800;
        REQUIRE(mix.commands().try_push(stop));
        const auto tail = render(mix, 256);
        CHECK(tail.front() == doctest::Approx(0.75 - 1.0 / 240.0).epsilon(0.001));
        CHECK(testing::largest_step(tail, 2, 0) <= 1.0f / 240.0f + 0.001f);
        CHECK(tail[2 * 179] == 0.0f);
        CHECK(mix.slot_cursor(0) == 496);
        CHECK(mix.slot_state(0) == voice_state::STOPPED);
        const auto events = drain(mix);
        CHECK(count_events(events, event_kind::PAUSED) == 0);
        CHECK(count_events(events, event_kind::STOPPED) == 1);
    }

    TEST_CASE("regression - #374 a shorter stop during a pause ends before the last clip frame") {
        mixer mix(48000);
        testing::wav_spec spec = {};
        spec.frameCount = 350;
        const auto pcm = testing::make_pcm(spec);
        REQUIRE(mix.commands().try_push(play_command(*pcm, 0, 1)));
        static_cast<void>(render(mix, 256));
        voice_command pause = simple_command(command_kind::PAUSE, 0, 1);
        pause.fadeFrames = 240;
        REQUIRE(mix.commands().try_push(pause));
        static_cast<void>(render(mix, 60));
        voice_command stop = simple_command(command_kind::STOP, 0, 1);
        stop.fadeFrames = 24;
        REQUIRE(mix.commands().try_push(stop));
        static_cast<void>(render(mix, 256));
        CHECK(mix.slot_cursor(0) == 340);
        CHECK(mix.slot_state(0) == voice_state::STOPPED);
        const auto events = drain(mix);
        CHECK(count_events(events, event_kind::STOPPED) == 1);
        CHECK(count_events(events, event_kind::FINISHED) == 0);
        CHECK(count_events(events, event_kind::PAUSED) == 0);
    }

    TEST_CASE("regression - #374 a source ending inside its pause fade finishes instead of staying paused") {
        mixer mix(48000);
        testing::wav_spec spec = {};
        spec.frameCount = 300;
        const auto pcm = testing::make_pcm(spec);
        REQUIRE(mix.commands().try_push(play_command(*pcm, 0, 1)));
        static_cast<void>(render(mix, 256));
        voice_command pause = simple_command(command_kind::PAUSE, 0, 1);
        pause.fadeFrames = 240;
        REQUIRE(mix.commands().try_push(pause));
        static_cast<void>(render(mix, 256));
        CHECK(mix.slot_cursor(0) == 300);
        CHECK(mix.slot_state(0) == voice_state::FINISHED);
        const auto events = drain(mix);
        CHECK(count_events(events, event_kind::PAUSED) == 0);
        CHECK(count_events(events, event_kind::FINISHED) == 1);
    }

    TEST_CASE("regression - #374 a pause at the end of the stream ring holds only the frames actually heard") {
        mixer mix(48000);
        stream_ring ring(512);
        ring.reset(2);
        const std::vector<f32> samples(257 * MIX_CHANNELS, 1.0f);
        REQUIRE(ring.push_frames(samples) == 257);
        voice_command play = simple_command(command_kind::PLAY, 0, 1);
        play.payload.play = play_payload{};
        play.payload.play.stream = &ring;
        play.payload.play.channels = 2;
        play.payload.play.clipFrames = 48000;
        REQUIRE(mix.commands().try_push(play));
        static_cast<void>(render(mix, 240));
        voice_command pause = simple_command(command_kind::PAUSE, 0, 1);
        pause.fadeFrames = 240;
        REQUIRE(mix.commands().try_push(pause));
        SUBCASE("the decoder has finished") {
            ring.set_end_of_stream(true);
            static_cast<void>(render(mix, 256));
            CHECK(mix.slot_cursor(0) == 257);
            CHECK(mix.slot_state(0) == voice_state::FINISHED);
            CHECK(count_events(drain(mix), event_kind::FINISHED) == 1);
        }
        SUBCASE("the decoder has more frames to come") {
            const auto tail = render(mix, 256);
            CHECK(tail.front() == doctest::Approx(239.0 / 240.0));
            CHECK(tail[2 * 16] == 0.0f);
            CHECK(mix.slot_cursor(0) == 256);
            CHECK(mix.slot_state(0) == voice_state::PAUSED);
            CHECK(count_events(drain(mix), event_kind::PAUSED) == 1);
            REQUIRE(ring.push_frames(samples) == 257);
            CHECK(testing::peak_of(render(mix, 256)) == 0.0f);
            CHECK(mix.slot_cursor(0) == 256);
            voice_command resume = simple_command(command_kind::RESUME, 0, 1);
            resume.fadeFrames = 240;
            REQUIRE(mix.commands().try_push(resume));
            const auto head = render(mix, 240);
            CHECK(head.front() == doctest::Approx(1.0 / 240.0));
            CHECK(head.back() == 1.0f);
            CHECK(mix.slot_cursor(0) == 496);
        }
    }

    TEST_CASE("regression - #374 resuming an empty stream waits for samples before fading in") {
        mixer mix(48000);
        stream_ring ring(512);
        ring.reset(2);
        const std::vector<f32> samples(257 * MIX_CHANNELS, 1.0f);
        REQUIRE(ring.push_frames(samples) == 257);
        voice_command play = simple_command(command_kind::PLAY, 0, 1);
        play.payload.play = play_payload{};
        play.payload.play.stream = &ring;
        play.payload.play.channels = 2;
        play.payload.play.clipFrames = 48000;
        REQUIRE(mix.commands().try_push(play));
        static_cast<void>(render(mix, 240));
        voice_command pause = simple_command(command_kind::PAUSE, 0, 1);
        pause.fadeFrames = 240;
        REQUIRE(mix.commands().try_push(pause));
        static_cast<void>(render(mix, 240));
        REQUIRE(mix.slot_state(0) == voice_state::PAUSED);
        REQUIRE(mix.slot_cursor(0) == 256);

        voice_command resume = simple_command(command_kind::RESUME, 0, 1);
        resume.fadeFrames = 240;
        REQUIRE(mix.commands().try_push(resume));
        CHECK(testing::peak_of(render(mix, 256)) == 0.0f);
        CHECK(mix.slot_cursor(0) == 256);
        const std::vector<f32> partial(60 * MIX_CHANNELS, 1.0f);
        REQUIRE(ring.push_frames(partial) == 60);
        const auto head = render(mix, 256);
        CHECK(head.front() == doctest::Approx(1.0 / 240.0));
        CHECK(head[2 * 59] == doctest::Approx(0.25));
        CHECK(head[2 * 60] == 0.0f);
        CHECK(mix.slot_cursor(0) == 316);
        REQUIRE(ring.push_frames(samples) == 257);
        const auto rest = render(mix, 180);
        CHECK(rest.front() == doctest::Approx(61.0 / 240.0));
        CHECK(rest.back() == 1.0f);
        CHECK(mix.slot_cursor(0) == 496);
    }

    TEST_CASE("mixer - a generation mismatch drops a stale command") {
        mixer mix(48000);
        const std::shared_ptr<const pcm_buffer> pcm = testing::make_sine_pcm(440.0, 1.0);
        REQUIRE(mix.commands().try_push(play_command(*pcm, 0, 2)));
        static_cast<void>(render(mix, 16));

        voice_command stalePause = simple_command(command_kind::PAUSE, 0, 1);
        REQUIRE(mix.commands().try_push(stalePause));
        static_cast<void>(render(mix, 16));
        CHECK(mix.slot_state(0) == voice_state::PLAYING);
        CHECK(mix.commands_dropped() == 1);

        voice_command pause = simple_command(command_kind::PAUSE, 0, 2);
        REQUIRE(mix.commands().try_push(pause));
        static_cast<void>(render(mix, 16));
        CHECK(mix.slot_state(0) == voice_state::PAUSED);
        const std::vector<voice_event> events = drain(mix);
        CHECK(count_events(events, event_kind::STARTED) == 1);
        CHECK(count_events(events, event_kind::PAUSED) == 1);
        CHECK(events.back().generation == 2);

        voice_command outOfRange = simple_command(command_kind::PAUSE, MAX_VOICES + 5, 1);
        REQUIRE(mix.commands().try_push(outOfRange));
        static_cast<void>(render(mix, 16));
        CHECK(mix.commands_dropped() == 2);
    }

    TEST_CASE("mixer - event ring overflow sets eventsDropped without losing the FINISHED state") {
        mixer mix(48000);
        audio_format format = {};
        format.channels = 1;
        const pcm_buffer tiny(format, std::vector<f32>(4, 0.1f));
        voice_command looping = play_command(tiny, 0, 1);
        looping.payload.play.loop = true;
        REQUIRE(mix.commands().try_push(looping));
        // Every 4 frames one LOOPED event: 48000 frames produce far more than the ring holds.
        static_cast<void>(render(mix, 48000));
        CHECK(mix.events_dropped() > 0);
        CHECK(mix.loops() == 12000);

        const pcm_buffer finishing(format, std::vector<f32>(100, 0.2f));
        REQUIRE(mix.commands().try_push(play_command(finishing, 1, 1)));
        static_cast<void>(render(mix, 256));
        CHECK(mix.slot_state(1) == voice_state::FINISHED);
        CHECK(mix.slot_cursor(1) == 100);
        CHECK(mix.slot_generation(1) == 1);
    }

    TEST_CASE("mixer - STOP fades to silence then reports STOPPED") {
        mixer mix(48000);
        const std::shared_ptr<const pcm_buffer> pcm = testing::make_sine_pcm(440.0, 1.0, 1.0f);
        REQUIRE(mix.commands().try_push(play_command(*pcm, 0, 1)));
        static_cast<void>(render(mix, 256));
        voice_command stop = simple_command(command_kind::STOP, 0, 1);
        stop.fadeFrames = 96;
        REQUIRE(mix.commands().try_push(stop));
        static_cast<void>(render(mix, 256));
        CHECK(mix.slot_state(0) == voice_state::STOPPED);
        const std::vector<voice_event> events = drain(mix);
        CHECK(count_events(events, event_kind::STOPPED) == 1);
        CHECK(count_events(events, event_kind::FINISHED) == 0);
    }

    TEST_CASE("mixer - group gain, group pause and master pause apply at the top of the block") {
        mixer mix(48000);
        const std::shared_ptr<const pcm_buffer> pcm = testing::make_pcm([] {
            testing::wav_spec spec = {};
            spec.shape = testing::wave_shape::SQUARE;
            spec.frequency = 1.0;
            spec.amplitude = 1.0f;
            spec.channels = 2;
            return spec;
        }());
        voice_command play = play_command(*pcm, 0, 1);
        play.groupIndex = 3;
        REQUIRE(mix.commands().try_push(play));
        voice_command groupGain = {};
        groupGain.kind = command_kind::SET_GROUP_GAIN;
        groupGain.groupIndex = 3;
        groupGain.payload.scalar = 0.25f;
        REQUIRE(mix.commands().try_push(groupGain));
        std::vector<f32> out = render(mix, 16);
        CHECK(out[0] == doctest::Approx(0.25));
        CHECK(mix.group_gain(3) == doctest::Approx(0.25));

        voice_command groupPause = {};
        groupPause.kind = command_kind::SET_GROUP_PAUSED;
        groupPause.groupIndex = 3;
        groupPause.payload.flag = true;
        REQUIRE(mix.commands().try_push(groupPause));
        const u64 cursorBefore = mix.slot_cursor(0);
        out = render(mix, 16);
        CHECK(out[0] == doctest::Approx(0.0));
        CHECK(mix.slot_cursor(0) == cursorBefore);
        CHECK(mix.group_paused(3));
        groupPause.payload.flag = false;
        REQUIRE(mix.commands().try_push(groupPause));

        voice_command masterPause = {};
        masterPause.kind = command_kind::SET_MASTER_PAUSED;
        masterPause.payload.flag = true;
        REQUIRE(mix.commands().try_push(masterPause));
        out = render(mix, 16);
        CHECK(out[0] == doctest::Approx(0.0));
        CHECK(mix.master_paused());
        CHECK(mix.slot_cursor(0) == cursorBefore);
    }

    TEST_CASE("regression - code sweep F320 a group gain change ramps over its fade: no step exceeds the ramp slope") {
        // A group or master gain change reached the mix as one step: a click on every volume slider move.
        mixer mix(48000);
        const std::shared_ptr<const pcm_buffer> pcm = constant_pcm();
        voice_command play = play_command(*pcm, 0, 1);
        play.groupIndex = 3;
        REQUIRE(mix.commands().try_push(play));
        std::vector<f32> whole = render(mix, 256);

        // 600 frames: the ramp runs through two whole blocks of 256 and ends inside the third.
        REQUIRE(mix.commands().try_push(group_gain_command(3, 0.25f, 600)));
        const std::vector<f32> out = render(mix, 1024);
        whole.insert(whole.end(), out.begin(), out.end());   // with the last samples at the old gain
        const f32 slope = 0.75f / 600.0f;
        CHECK(testing::largest_step(whole, 2, 0) <= slope + 1.0e-5f);
        CHECK(testing::largest_step(whole, 2, 1) <= slope + 1.0e-5f);
        CHECK(out[0] == doctest::Approx(1.0 - 0.75 / 600.0).epsilon(1.0e-4));
        CHECK(out[2 * 299] == doctest::Approx(1.0 - 0.75 * 300.0 / 600.0).epsilon(1.0e-4));
        CHECK(out[2 * 598] == doctest::Approx(0.25 + 0.75 / 600.0).epsilon(1.0e-4));
        CHECK(out[2 * 599] == doctest::Approx(0.25).epsilon(1.0e-5));
        CHECK(out[2 * 1023] == doctest::Approx(0.25).epsilon(1.0e-5));
        CHECK(mix.group_gain(3) == doctest::Approx(0.25));
    }

    TEST_CASE("regression - code sweep F320 a new group gain during a ramp goes on from the gain reached") {
        mixer mix(48000);
        const std::shared_ptr<const pcm_buffer> pcm = constant_pcm();
        voice_command play = play_command(*pcm, 0, 1);
        play.groupIndex = 3;
        REQUIRE(mix.commands().try_push(play));
        static_cast<void>(render(mix, 256));

        REQUIRE(mix.commands().try_push(group_gain_command(3, 0.0f, 480)));
        std::vector<f32> out = render(mix, 100);
        const f64 reached = 1.0 - 100.0 / 480.0;
        CHECK(out[2 * 99] == doctest::Approx(reached).epsilon(1.0e-4));
        CHECK(mix.group_gain(3) == doctest::Approx(reached).epsilon(1.0e-4));

        REQUIRE(mix.commands().try_push(group_gain_command(3, 1.0f, 240)));
        const std::vector<f32> back = render(mix, 512);
        CHECK(back[0] == doctest::Approx(reached + (1.0 - reached) / 240.0).epsilon(1.0e-4));
        CHECK(back[2 * 239] == doctest::Approx(1.0).epsilon(1.0e-5));
        CHECK(back[2 * 511] == doctest::Approx(1.0).epsilon(1.0e-5));
        out.insert(out.end(), back.begin(), back.end());
        CHECK(testing::largest_step(out, 2, 0) <= 1.0f / 480.0f + 1.0e-5f);
    }

    TEST_CASE("regression - code sweep F320 the voices of a group share its ramp and another group keeps its gain") {
        mixer mix(48000);
        const std::shared_ptr<const pcm_buffer> pcm = constant_pcm();
        voice_command first = play_command(*pcm, 0, 1, 0.25f);
        first.groupIndex = 3;
        voice_command second = play_command(*pcm, 1, 1, 0.25f);
        second.groupIndex = 3;
        voice_command other = play_command(*pcm, 2, 1, 0.25f);
        other.groupIndex = 4;
        REQUIRE(mix.commands().try_push(first));
        REQUIRE(mix.commands().try_push(second));
        REQUIRE(mix.commands().try_push(other));
        std::vector<f32> whole = render(mix, 256);
        CHECK(whole[2 * 255] == doctest::Approx(0.75));

        REQUIRE(mix.commands().try_push(group_gain_command(3, 0.0f, 240)));
        const std::vector<f32> out = render(mix, 512);
        whole.insert(whole.end(), out.begin(), out.end());   // with the last samples at the old gain
        // Two voices of 0.25 follow the ramp of group 3; the voice of group 4 stays at 0.25.
        CHECK(testing::largest_step(whole, 2, 0) <= 0.5f / 240.0f + 1.0e-5f);
        CHECK(out[0] == doctest::Approx(0.25 + 0.5 * (1.0 - 1.0 / 240.0)).epsilon(1.0e-4));
        CHECK(out[2 * 119] == doctest::Approx(0.25 + 0.5 * 0.5).epsilon(1.0e-4));
        CHECK(out[2 * 239] == doctest::Approx(0.25).epsilon(1.0e-5));
        CHECK(out[2 * 511] == doctest::Approx(0.25).epsilon(1.0e-5));
        CHECK(mix.group_gain(4) == doctest::Approx(1.0));
    }

    TEST_CASE("mixer - a group gain change applies at once while no voice of the group sounds") {
        // The ramp protects sound that is playing. A gain set before the first voice of a group starts (a saved
        // volume applied at start-up, then the music) must not let that voice begin at the old gain.
        mixer mix(48000);
        const std::shared_ptr<const pcm_buffer> pcm = constant_pcm();
        voice_command play = play_command(*pcm, 0, 1);
        play.groupIndex = 3;

        SUBCASE("the gain arrives before the voice") {
            REQUIRE(mix.commands().try_push(group_gain_command(3, 0.25f, 240)));
            REQUIRE(mix.commands().try_push(play));
        }

        SUBCASE("the gain arrives behind the voice, in the same block") {
            REQUIRE(mix.commands().try_push(play));
            REQUIRE(mix.commands().try_push(group_gain_command(3, 0.25f, 240)));
        }

        SUBCASE("only a voice of another group sounds") {
            voice_command other = play_command(*pcm, 1, 1, 0.0f);
            other.groupIndex = 4;
            REQUIRE(mix.commands().try_push(other));
            static_cast<void>(render(mix, 256));
            REQUIRE(mix.commands().try_push(group_gain_command(3, 0.25f, 240)));
            REQUIRE(mix.commands().try_push(play));
        }

        const std::vector<f32> out = render(mix, 256);
        CHECK(out[0] == doctest::Approx(0.25));
        CHECK(out[2 * 255] == doctest::Approx(0.25));
        CHECK(mix.group_gain(3) == doctest::Approx(0.25));
    }

    TEST_CASE("regression - code sweep F320 a voice does not start at the old gain of a group nothing sounds in") {
        // One update can silence the voice of a group, change the group's gain and start another voice there. The
        // new voice was heard at the old gain for the length of the ramp.
        mixer mix(48000);
        const std::shared_ptr<const pcm_buffer> pcm = constant_pcm();
        voice_command music = play_command(*pcm, 0, 1);
        music.groupIndex = 3;
        voice_command jingle = play_command(*pcm, 1, 1);
        jingle.groupIndex = 3;
        const voice_command pause = simple_command(command_kind::PAUSE, 0, 1);
        const voice_command mute = group_gain_command(3, 0.0f, 240);

        SUBCASE("paused before the gain") {
            REQUIRE(mix.commands().try_push(music));
            static_cast<void>(render(mix, 256));
            REQUIRE(mix.commands().try_push(pause));
            REQUIRE(mix.commands().try_push(mute));
        }

        SUBCASE("paused behind the gain") {
            REQUIRE(mix.commands().try_push(music));
            static_cast<void>(render(mix, 256));
            REQUIRE(mix.commands().try_push(mute));
            REQUIRE(mix.commands().try_push(pause));
        }

        SUBCASE("moved to another group") {
            REQUIRE(mix.commands().try_push(music));
            static_cast<void>(render(mix, 256));
            REQUIRE(mix.commands().try_push(group_gain_command(4, 0.0f, 0)));
            voice_command move = simple_command(command_kind::SET_GROUP, 0, 1);
            move.groupIndex = 4;
            REQUIRE(mix.commands().try_push(move));
            REQUIRE(mix.commands().try_push(mute));
        }

        SUBCASE("ended inside the last block") {
            testing::wav_spec spec = {};
            spec.channels = 2;
            spec.frameCount = 200;
            const std::shared_ptr<const pcm_buffer> brief = testing::make_pcm(spec);
            voice_command last = play_command(*brief, 0, 1);
            last.groupIndex = 3;
            last.payload.play.loop = false;
            REQUIRE(mix.commands().try_push(last));
            static_cast<void>(render(mix, 256));
            REQUIRE(mix.slot_state(0) == voice_state::FINISHED);
            REQUIRE(mix.commands().try_push(mute));
        }

        REQUIRE(mix.commands().try_push(jingle));
        const std::vector<f32> out = render(mix, 256);
        CHECK(testing::peak_of(out) == 0.0f);
        CHECK(mix.group_gain(3) == 0.0f);
    }

    TEST_CASE("mixer - a group gain change reaches a paused voice's group at once") {
        // A paused voice is not mixed, so nothing can click: when it resumes it plays at the new gain.
        mixer mix(48000);
        const std::shared_ptr<const pcm_buffer> pcm = constant_pcm();
        voice_command play = play_command(*pcm, 0, 1);
        play.groupIndex = 3;
        REQUIRE(mix.commands().try_push(play));
        static_cast<void>(render(mix, 256));
        REQUIRE(mix.commands().try_push(simple_command(command_kind::PAUSE, 0, 1)));
        static_cast<void>(render(mix, 256));

        REQUIRE(mix.commands().try_push(group_gain_command(3, 0.25f, 240)));
        REQUIRE(mix.commands().try_push(simple_command(command_kind::RESUME, 0, 1)));
        const std::vector<f32> out = render(mix, 256);
        CHECK(out[0] == doctest::Approx(0.25));
        CHECK(out[2 * 255] == doctest::Approx(0.25));
    }

    TEST_CASE("regression - audio review 8 STOP on a PAUSED voice produces no audio and reports STOPPED") {
        mixer mix(48000);
        const std::shared_ptr<const pcm_buffer> pcm = testing::make_sine_pcm(440.0, 1.0, 1.0f);
        REQUIRE(mix.commands().try_push(play_command(*pcm, 0, 1)));
        static_cast<void>(render(mix, 256));
        REQUIRE(mix.commands().try_push(simple_command(command_kind::PAUSE, 0, 1)));
        static_cast<void>(render(mix, 256));
        CHECK(mix.slot_state(0) == voice_state::PAUSED);
        static_cast<void>(drain(mix));

        voice_command stop = simple_command(command_kind::STOP, 0, 1);
        stop.fadeFrames = 240;
        REQUIRE(mix.commands().try_push(stop));
        const std::vector<f32> out = render(mix, 256);
        CHECK(testing::peak_of(out) == doctest::Approx(0.0));
        CHECK(mix.slot_state(0) == voice_state::STOPPED);
        CHECK(mix.active_voices() == 0);
        const std::vector<voice_event> events = drain(mix);
        CHECK(count_events(events, event_kind::STOPPED) == 1);
        CHECK(count_events(events, event_kind::RESUMED) == 0);
    }

    TEST_CASE("regression - code sweep F022 STOP under a paused group or master ends the voice at once") {
        voice_command freeze = {};
        freeze.payload.flag = true;
        SUBCASE("a paused group") {
            freeze.kind = command_kind::SET_GROUP_PAUSED;
            freeze.groupIndex = 3;
        }
        SUBCASE("the master pause") {
            freeze.kind = command_kind::SET_MASTER_PAUSED;
        }

        mixer mix(48000);
        const std::shared_ptr<const pcm_buffer> pcm = testing::make_sine_pcm(440.0, 1.0, 1.0f);
        voice_command play = play_command(*pcm, 0, 1);
        play.groupIndex = 3;
        REQUIRE(mix.commands().try_push(play));
        static_cast<void>(render(mix, 256));
        REQUIRE(mix.commands().try_push(freeze));
        static_cast<void>(render(mix, 256));
        CHECK(mix.slot_state(0) == voice_state::PLAYING);
        static_cast<void>(drain(mix));

        voice_command stop = simple_command(command_kind::STOP, 0, 1);
        stop.fadeFrames = 240;
        REQUIRE(mix.commands().try_push(stop));
        const std::vector<f32> out = render(mix, 256);
        CHECK(testing::peak_of(out) == doctest::Approx(0.0));
        CHECK(mix.slot_state(0) == voice_state::STOPPED);
        CHECK(mix.active_voices() == 0);
        const std::vector<voice_event> events = drain(mix);
        CHECK(count_events(events, event_kind::STOPPED) == 1);
    }

    TEST_CASE("regression - code sweep F022 a group pause during a STOP fade ends the voice at once") {
        mixer mix(48000);
        const std::shared_ptr<const pcm_buffer> pcm = testing::make_sine_pcm(440.0, 1.0, 1.0f);
        voice_command play = play_command(*pcm, 0, 1);
        play.groupIndex = 3;
        REQUIRE(mix.commands().try_push(play));
        static_cast<void>(render(mix, 256));

        voice_command stop = simple_command(command_kind::STOP, 0, 1);
        stop.fadeFrames = 4800;
        REQUIRE(mix.commands().try_push(stop));
        static_cast<void>(render(mix, 256));
        CHECK(mix.slot_state(0) == voice_state::STOPPING);
        static_cast<void>(drain(mix));

        voice_command groupPause = {};
        groupPause.kind = command_kind::SET_GROUP_PAUSED;
        groupPause.groupIndex = 3;
        groupPause.payload.flag = true;
        REQUIRE(mix.commands().try_push(groupPause));
        const std::vector<f32> out = render(mix, 256);
        CHECK(testing::peak_of(out) == doctest::Approx(0.0));
        CHECK(mix.slot_state(0) == voice_state::STOPPED);
        CHECK(mix.active_voices() == 0);
        CHECK(count_events(drain(mix), event_kind::STOPPED) == 1);

        // Unpausing the group brings nothing back: the slot is free for the next PLAY.
        groupPause.payload.flag = false;
        REQUIRE(mix.commands().try_push(groupPause));
        CHECK(testing::peak_of(render(mix, 256)) == doctest::Approx(0.0));
        CHECK(mix.slot_state(0) == voice_state::STOPPED);
    }

    TEST_CASE("regression - audio review 9 SET_DOWNMIX switches a stereo voice between the two pan laws") {
        mixer mix(48000);
        audio_format format = {};
        format.channels = 2;
        std::vector<f32> samples(2000, 0.0f);
        for (usize frame = 0; frame < 1000; ++frame) {
            samples[frame * 2] = 0.8f;
            samples[frame * 2 + 1] = 0.2f;
        }
        const pcm_buffer pcm(format, samples);
        REQUIRE(mix.commands().try_push(play_command(pcm, 0, 1)));
        std::vector<f32> out = render(mix, 10);
        CHECK(out[0] == doctest::Approx(0.8));
        CHECK(out[1] == doctest::Approx(0.2));

        voice_command downmix = simple_command(command_kind::SET_DOWNMIX, 0, 1);
        downmix.payload.flag = true;
        REQUIRE(mix.commands().try_push(downmix));
        out = render(mix, 10);
        const f32 centre = 0.5f * std::cos(0.25f * 3.14159265f);
        CHECK(out[0] == doctest::Approx(static_cast<f64>(centre)).epsilon(1.0e-4));
        CHECK(out[1] == doctest::Approx(static_cast<f64>(centre)).epsilon(1.0e-4));
        CHECK(mix.slot(0).downmix);

        downmix.payload.flag = false;
        REQUIRE(mix.commands().try_push(downmix));
        out = render(mix, 10);
        CHECK(out[0] == doctest::Approx(0.8));
        CHECK(out[1] == doctest::Approx(0.2));

        // A mono voice never downmixes, whatever the flag says.
        const std::shared_ptr<const pcm_buffer> mono = testing::make_sine_pcm(440.0, 1.0);
        REQUIRE(mix.commands().try_push(play_command(*mono, 1, 1)));
        voice_command monoDownmix = simple_command(command_kind::SET_DOWNMIX, 1, 1);
        monoDownmix.payload.flag = true;
        REQUIRE(mix.commands().try_push(monoDownmix));
        static_cast<void>(render(mix, 10));
        CHECK_FALSE(mix.slot(1).downmix);
    }

    TEST_CASE("regression - audio review 4 PLAY publishes the new occupant's state with its generation") {
        // The two stores cannot interleave with a reader in a single-threaded test; this pins the
        // observable half of the contract documented on mixer_voice: once slot_generation() reports
        // the new occupant, slot_state() and slot_cursor() are the new occupant's, never the
        // previous one's FINISHED.
        mixer mix(48000);
        audio_format format = {};
        format.channels = 1;
        const pcm_buffer tiny(format, std::vector<f32>(100, 0.2f));
        REQUIRE(mix.commands().try_push(play_command(tiny, 0, 1)));
        static_cast<void>(render(mix, 256));
        CHECK(mix.slot_state(0) == voice_state::FINISHED);
        CHECK(mix.slot_generation(0) == 1);
        static_cast<void>(drain(mix));

        const std::shared_ptr<const pcm_buffer> longer = testing::make_sine_pcm(440.0, 1.0);
        voice_command replay = play_command(*longer, 0, 2);
        replay.payload.play.startFrame = 1000;
        REQUIRE(mix.commands().try_push(replay));
        static_cast<void>(render(mix, 16));
        CHECK(mix.slot_generation(0) == 2);
        CHECK(mix.slot_state(0) == voice_state::PLAYING);
        CHECK(mix.slot_cursor(0) == 1016);
        const std::vector<voice_event> events = drain(mix);
        REQUIRE(events.size() == 1);
        CHECK(events[0].kind == event_kind::STARTED);
        CHECK(events[0].generation == 2);
        CHECK(events[0].frame == 1000);
    }

    TEST_CASE("regression - audio review 5 SEEK counts per occupant once the cursor has moved") {
        // The engine reports its own seek target until slot_seeks_applied() catches up with the SEEKs it
        // sent, so the count must cover exactly the SEEKs this occupant applied: stale ones do not count
        // and PLAY starts it again.
        mixer mix(48000);
        const std::shared_ptr<const pcm_buffer> pcm = testing::make_sine_pcm(440.0, 1.0);
        REQUIRE(mix.commands().try_push(play_command(*pcm, 0, 1)));
        static_cast<void>(render(mix, 16));
        CHECK(mix.slot_seeks_applied(0) == 0);

        voice_command seek = simple_command(command_kind::SEEK, 0, 1);
        seek.payload.frame = 24000;
        REQUIRE(mix.commands().try_push(seek));
        CHECK(mix.slot_seeks_applied(0) == 0);   // still in the ring
        static_cast<void>(render(mix, 16));
        CHECK(mix.slot_seeks_applied(0) == 1);
        CHECK(mix.slot_cursor(0) == 24016);

        voice_command staleSeek = simple_command(command_kind::SEEK, 0, 7);
        staleSeek.payload.frame = 100;
        REQUIRE(mix.commands().try_push(staleSeek));
        static_cast<void>(render(mix, 16));
        CHECK(mix.slot_seeks_applied(0) == 1);
        CHECK(mix.slot_cursor(0) == 24032);

        REQUIRE(mix.commands().try_push(play_command(*pcm, 0, 2)));
        static_cast<void>(render(mix, 16));
        CHECK(mix.slot_generation(0) == 2);
        CHECK(mix.slot_seeks_applied(0) == 0);
    }

    TEST_CASE("mixer - render allocates nothing") {
        mixer mix(48000);
        const std::shared_ptr<const pcm_buffer> pcm = testing::make_sine_pcm(440.0, 1.0, 0.1f, 2);
        for (u32 slot = 0; slot < MAX_VOICES; ++slot) {
            voice_command play = play_command(*pcm, slot, 1, 0.01f);
            play.payload.play.loop = true;
            REQUIRE(mix.commands().try_push(play));
        }
        std::vector<f32> out(480 * MIX_CHANNELS, 0.0f);
        mix.render(out.data(), 480);
        testing::allocation_scope scope = {};
        mix.render(out.data(), 480);
        mix.render(out.data(), 480);
        const u64 allocations = scope.allocation_count();
        CHECK(allocations == 0);
        CHECK(mix.active_voices() == MAX_VOICES);
    }
}
