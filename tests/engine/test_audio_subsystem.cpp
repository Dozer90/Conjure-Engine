#include "conjure/testing/doctest.h"

#include "conjure/testing/log_capture.h"
#include "engine_test_support.h"

#include "conjure/assets/asset_manager.h"
#include "conjure/assets/asset_ref.h"
#include "conjure/assets/asset_slot.h"
#include "conjure/assets/asset_source.h"
#include "conjure/assets/asset_types.h"
#include "conjure/assets/cooked_blob.h"
#include "conjure/audio/audio_engine.h"
#include "conjure/audio/audio_types.h"
#include "conjure/audio/clip.h"
#include "conjure/audio/clip_asset.h"
#include "conjure/audio/components.h"
#include "conjure/audio/mix_groups.h"
#include "conjure/audio/null_backend.h"
#include "conjure/audio/spatialisation.h"
#include "conjure/audio/voice.h"
#include "conjure/core/json/document.h"
#include "conjure/core/json/writer.h"
#include "conjure/core/log.h"
#include "conjure/core/math.h"
#include "conjure/core/string_id.h"
#include "conjure/core/types.h"
#include "conjure/core/uuid.h"
#include "conjure/core/vfs/memory_file_system.h"
#include "conjure/ecs/command_buffer.h"
#include "conjure/ecs/component_registry.h"
#include "conjure/ecs/world.h"
#include "conjure/engine/application.h"
#include "conjure/engine/engine_config.h"
#include "conjure/scene/components.h"
#include "conjure/scene/scene.h"
#include "conjure/scene/scene_manager.h"
#include "conjure/scene/scene_serializer.h"
#include "conjure/scene/scene_snapshot.h"
#include "engine/subsystems/audio_components.h"
#include "engine/subsystems/audio_subsystem.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <initializer_list>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// audio_subsystem (docs/design/06_engine_loop.md 3.4 step 11, 09 R50/R52): the settings mapping, the
// component registration whatever the enabled flag says, and engine.audio_sync consuming playback requests,
// publishing the listener and clearing stale state on the null backend, and the ownership of component
// voices: every voice a source started is given back when it ends, is replaced, is switched off or loses its
// component. A source that is switched off is silent and starts over when it is on again; listeners of which none
// is on make everything silent.

using namespace conjure;
using namespace conjure::engine;
using namespace conjure::testing;

namespace {

    [[nodiscard]] audio_subsystem *find_audio_subsystem(application &app) {
        for (const std::unique_ptr<engine_subsystem> &subsystem : app.subsystems()) {
            if (subsystem->name() == "audio") {
                return dynamic_cast<audio_subsystem *>(subsystem.get());
            }
        }
        return nullptr;
    }

    void append_u16(std::vector<std::byte> &out, u16 value) {
        out.push_back(static_cast<std::byte>(value & 0xFFu));
        out.push_back(static_cast<std::byte>(value >> 8));
    }

    void append_u32(std::vector<std::byte> &out, u32 value) {
        append_u16(out, static_cast<u16>(value & 0xFFFFu));
        append_u16(out, static_cast<u16>(value >> 16));
    }

    void append_tag(std::vector<std::byte> &out, std::string_view tag) {
        for (const char character : tag) {
            out.push_back(static_cast<std::byte>(character));
        }
    }

    /// <summary>
    /// A canonical WAV (RIFF + fmt + data): 16-bit PCM, mono, 48 kHz, 4800 frames (0.1 s) of a 440 Hz sine.
    /// </summary>
    [[nodiscard]] std::vector<std::byte> make_wav() {
        constexpr u32 SAMPLE_RATE = 48000;
        constexpr u32 FRAMES = 4800;
        constexpr u32 DATA_BYTES = FRAMES * 2;
        std::vector<std::byte> bytes = {};
        bytes.reserve(44 + DATA_BYTES);
        append_tag(bytes, "RIFF");
        append_u32(bytes, 36 + DATA_BYTES);
        append_tag(bytes, "WAVE");
        append_tag(bytes, "fmt ");
        append_u32(bytes, 16);
        append_u16(bytes, 1);                   // PCM
        append_u16(bytes, 1);                   // mono
        append_u32(bytes, SAMPLE_RATE);
        append_u32(bytes, SAMPLE_RATE * 2);     // byte rate
        append_u16(bytes, 2);                   // block align
        append_u16(bytes, 16);                  // bits per sample
        append_tag(bytes, "data");
        append_u32(bytes, DATA_BYTES);
        constexpr f64 RADIANS_PER_FRAME = 440.0 * static_cast<f64>(math::TWO_PI) / static_cast<f64>(SAMPLE_RATE);
        for (u32 frame = 0; frame < FRAMES; ++frame) {
            const f64 phase = static_cast<f64>(frame) * RADIANS_PER_FRAME;
            append_u16(bytes, static_cast<u16>(static_cast<i16>(std::sin(phase) * 16000.0)));
        }
        return bytes;
    }

    /// <summary>
    /// A headless application on the null audio backend with one loaded clip, for the cases that need a
    /// source to really play. Destroyed in the order the asset manager asks for: handle, then application.
    /// </summary>
    struct audio_fixture {
        application app;                            // no default: built from the test configuration
        audio_subsystem *subsystem = nullptr;
        assets::asset_id clipId = core::uuid(0xC11Bu, 0x1u);
        assets::asset_handle clip = {};

        audio_fixture() :
            audio_fixture(engine_test::inline_config()) {}

        explicit audio_fixture(const engine_config &config) :
            app(engine_test::make_desc(config)) {
            CONJURE_REQUIRE_OK(app.initialise());
            REQUIRE(app.context().audio != nullptr);
            subsystem = find_audio_subsystem(app);
            REQUIRE(subsystem != nullptr);

            const std::vector<std::byte> wav = make_wav();
            const core::result<std::vector<std::byte>> cooked = audio::cook_clip(wav, audio::clip_import_settings{});
            CONJURE_REQUIRE_OK(cooked);
            assets::cooked_blob_header header = {};
            header.type = assets::asset_type_traits<audio::audio_clip>::id();
            header.typeVersion = 1;
            header.importerVersion = 1;
            header.id = clipId;
            std::unique_ptr<assets::memory_asset_source> source = std::make_unique<assets::memory_asset_source>();
            source->add(assets::make_cooked_blob(header, {}, cooked.value()), "assets://sounds/beep.wav");
            app.context().assets->add_source(std::move(source));
            clip = app.context().assets->load(clipId);
            CONJURE_REQUIRE_OK(engine_test::step_until(app, [this] {
                return clip.is_terminal();
            }));
            REQUIRE(clip.state() == assets::asset_state::LOADED);
        }

        ~audio_fixture() {
            // The manager asserts on live handles at shutdown; the sources' references go with the world.
            app.context().world->clear();
            clip = assets::asset_handle{};
            app.shutdown();
        }

        audio_fixture(const audio_fixture &) = delete;
        audio_fixture &operator=(const audio_fixture &) = delete;

        /// <summary>
        /// A named entity with an audio_source over the clip (non-spatial, playOnStart), adjusted by 'edit'.
        /// </summary>
        template <typename EditFunction>
        [[nodiscard]] ecs::entity add_source(std::string_view name, EditFunction &&edit) {
            const core::result<ecs::entity> entity = app.context().scenes->active().create_entity(
              core::string_id::intern(name)
            );
            CONJURE_REQUIRE_OK(entity);
            audio::audio_source source = {};
            source.clip = app.context().assets->bind<audio::audio_clip>(clipId);
            source.spatial = false;
            source.playOnStart = true;
            edit(source);
            CONJURE_REQUIRE_OK(app.context().world->add<audio::audio_source>(entity.value(), source));
            return entity.value();
        }

        [[nodiscard]] audio::audio_source &source(ecs::entity entity) {
            audio::audio_source *found = app.context().world->get<audio::audio_source>(entity);
            REQUIRE(found != nullptr);
            return *found;
        }

        /// <summary>
        /// A named entity with an audio_listener of that gain.
        /// </summary>
        [[nodiscard]] ecs::entity add_listener(std::string_view name, f32 gain = 1.0f) {
            const core::result<ecs::entity> entity = app.context().scenes->active().create_entity(
              core::string_id::intern(name)
            );
            CONJURE_REQUIRE_OK(entity);
            audio::audio_listener listener = {};
            listener.gain = gain;
            CONJURE_REQUIRE_OK(app.context().world->add<audio::audio_listener>(entity.value(), listener));
            return entity.value();
        }

        /// <summary>
        /// Switches a component of an entity on or off.
        /// </summary>
        template <typename ComponentType>
        void enable(ecs::entity entity, bool enabled) {
            const ecs::component_id id = app.context().components->id_of<ComponentType>();
            CONJURE_REQUIRE_OK(app.context().world->set_component_enabled(entity, id, enabled));
        }

        void step(u32 frames = 1) {
            for (u32 frame = 0; frame < frames; ++frame) {
                CONJURE_REQUIRE_OK(app.step_frame());
            }
        }

        /// <summary>
        /// Whether anything can be heard: the null backend's output once the components' state has reached the
        /// mixer and its short ramps are over.
        /// </summary>
        [[nodiscard]] bool heard() {
            step(2);
            audio::null_backend *backend = app.context().audio->null_backend_instance();
            REQUIRE(backend != nullptr);
            backend->set_capture_frames(480);
            backend->render_frames(960);
            const std::span<const f32> samples = backend->captured();
            const bool sounds = std::any_of(samples.begin(), samples.end(), [](f32 sample) {
                return std::abs(sample) > 1.0e-4f;
            });
            backend->set_capture_frames(0);
            return sounds;
        }

        /// <summary>
        /// A looping voice of no component, as a one-shot a script plays has none. The case ends it.
        /// </summary>
        void play_directly() {
            audio::play_params params = {};
            params.loop = true;
            const assets::asset_ref<audio::audio_clip> direct = app.context().assets->bind<audio::audio_clip>(clipId);
            CONJURE_REQUIRE_OK(app.context().audio->play(direct, params));
        }

        [[nodiscard]] bool captured_silence() {
            const auto &backend = CONJURE_REQUIRE_NOT_NULL(app.context().audio->null_backend_instance());
            const auto samples = backend.captured();
            REQUIRE_FALSE(samples.empty());
            return std::all_of(samples.begin(), samples.end(), [](f32 sample) {
                return sample == 0.0f;
            });
        }

        [[nodiscard]] ecs::entity moving_source() {
            return add_source("moving", [](audio::audio_source &value) {
                value.loop = true;
                value.spatial = true;
                value.attenuation = audio::attenuation_model::NONE;
            });
        }

        // Only the drawn pose moves. Reading the simulation matrix would measure no motion.
        void draw_at(ecs::entity entity, f32 x) {
            scene::interpolated_transform poses = {};
            poses.previous.position.x = x;
            poses.current.position.x = x;
            ecs::world &world = *app.context().world;
            auto *current = world.get<scene::interpolated_transform>(entity);
            if (current != nullptr) {
                *current = poses;
                return;
            }
            CONJURE_REQUIRE_OK(world.add<scene::interpolated_transform>(entity, poses));
        }

        // The normal update renders before its spatial pass. Submit that pass, mix one sample and
        // read the mixer snapshot without advancing the scene a second time.
        [[nodiscard]] f64 mixer_step() {
            audio::audio_engine &engine = *app.context().audio;
            auto &backend = CONJURE_REQUIRE_NOT_NULL(engine.null_backend_instance());
            engine.update(0.0f);
            backend.render_frames(1);
            engine.update(0.0f);
            return rendered_step();
        }

        [[nodiscard]] f64 rendered_step() {
            const auto &backend = CONJURE_REQUIRE_NOT_NULL(app.context().audio->null_backend_instance());
            const auto &voices = backend.stats().voices;
            const auto playing = std::find_if(voices.begin(), voices.end(), [](const audio::null_voice_stats &slot) {
                return slot.state == audio::voice_state::PLAYING;
            });
            REQUIRE(playing != voices.end());
            return playing->step;
        }
    };

    [[nodiscard]] engine_config doppler_config() {
        engine_config config = engine_test::inline_config();
        config.audio.dopplerFactor = 1.0f;
        config.audio.speedOfSound = 120.0f;
        config.time.interpolatePhysics = true;
        return config;
    }

    constexpr std::string_view SILENCE = "nothing is heard until one is on";

    [[nodiscard]] usize count_warnings(const log_capture &logs, std::string_view text) {
        const std::vector<std::string> warnings = logs.messages(core::log_level::WARN);
        return static_cast<usize>(std::count_if(warnings.begin(), warnings.end(), [text](const std::string &line) {
            return line.find(text) != std::string::npos;
        }));
    }
}

TEST_SUITE("engine/audio_subsystem") {

    TEST_CASE("audio_subsystem - make_audio_settings maps the engine configuration one to one") {
        engine_config config = engine_config::defaults();
        config.audio.backend = audio_backend_choice::MINIAUDIO;
        config.audio.sampleRate = 44100;
        config.audio.deviceName = "Speakers";
        config.audio.masterGain = 0.5f;
        config.audio.dopplerFactor = 1.0f;
        config.audio.speedOfSound = 340.0f;
        audio_group_setting music = {};
        music.name = "music";
        music.gain = 0.8f;
        audio_group_setting voice = {};
        voice.name = "voice";
        voice.parent = "music";
        voice.gain = 0.9f;
        config.audio.groups = {music, voice};

        const audio::audio_settings settings = audio_subsystem::make_audio_settings(config, nullptr);
        CHECK(settings.backend == audio::audio_backend_kind::MINIAUDIO);
        CHECK(settings.sampleRate == 44100);
        CHECK(settings.deviceName == "Speakers");
        CHECK(settings.masterGain == 0.5f);
        CHECK(settings.dopplerFactor == 1.0f);
        CHECK(settings.speedOfSound == 340.0f);
        CHECK(settings.jobs == nullptr);
        REQUIRE(settings.groups.size() == 2);
        CHECK(settings.groups[0].name == core::string_id("music"));
        CHECK(settings.groups[0].parentName.is_null());
        CHECK(settings.groups[1].parentName == core::string_id("music"));
        CHECK(settings.groups[1].gain == 0.9f);

        config.audio.backend = audio_backend_choice::NULL_DEVICE;
        CHECK(audio_subsystem::make_audio_settings(config, nullptr).backend == audio::audio_backend_kind::NULL_BACKEND);
        config.audio.backend = audio_backend_choice::AUTO;
        CHECK(audio_subsystem::make_audio_settings(config, nullptr).backend == audio::audio_backend_kind::AUTO);
        config.headless = true;
        CHECK(audio_subsystem::make_audio_settings(config, nullptr).backend == audio::audio_backend_kind::NULL_BACKEND);
    }

    TEST_CASE("audio_subsystem - components and the clip type are registered even when audio is disabled") {
        engine_config config = engine_test::inline_config();
        config.audio.enabled = false;
        application app(engine_test::make_desc(config));
        CONJURE_REQUIRE_OK(app.initialise());
        CHECK(app.context().audio == nullptr);
        CHECK(app.context().components->find(core::string_id(audio::AUDIO_SOURCE_TYPE_NAME)).is_valid());
        CHECK(app.context().components->find(core::string_id(audio::AUDIO_LISTENER_TYPE_NAME)).is_valid());
        CHECK(app.context().assets->types().find("conjure.audio.clip") != nullptr);
        app.shutdown();
    }

    TEST_CASE("audio_subsystem - the null backend engine runs and the sync pass handles sources and listeners") {
        log_capture logs = {};
        engine_config config = engine_test::inline_config();
        audio_group_setting music = {};
        music.name = "music";
        config.audio.groups = {music};
        application app(engine_test::make_desc(config));
        CONJURE_REQUIRE_OK(app.initialise());
        REQUIRE(app.context().audio != nullptr);
        CHECK(app.context().audio->backend_kind() == audio::audio_backend_kind::NULL_BACKEND);
        CHECK(app.context().audio->find_group(core::string_id("music")).is_valid());
        audio_subsystem *subsystem = find_audio_subsystem(app);
        REQUIRE(subsystem != nullptr);

        scene::scene &active = app.context().scenes->active();
        ecs::world &world = *app.context().world;
        const core::result<ecs::entity> listener = active.create_entity(core::string_id("ears"));
        CONJURE_REQUIRE_OK(listener);
        CONJURE_REQUIRE_OK(world.add<audio::audio_listener>(listener.value()));
        const core::result<ecs::entity> speaker = active.create_entity(core::string_id("speaker"));
        CONJURE_REQUIRE_OK(speaker);
        audio::audio_source source = {};
        source.playOnStart = true;
        source.oneShot = true;
        source.group = core::string_id("music");
        source.playbackRequest = audio::audio_playback_request::PLAY;
        source.isPlaying = true;   // stale state as a copied component would carry it
        CONJURE_REQUIRE_OK(world.add<audio::audio_source>(speaker.value(), source));

        CONJURE_REQUIRE_OK(app.step_frame());
        const audio::audio_source *synced = world.get<audio::audio_source>(speaker.value());
        REQUIRE(synced != nullptr);
        // No clip is loaded: the request is consumed, nothing plays, the stale flag is cleared.
        CHECK(synced->playbackRequest == audio::audio_playback_request::NONE);
        CHECK_FALSE(synced->isPlaying);
        CHECK_FALSE(synced->handle.voice.is_valid());
        CHECK(subsystem->stats().requestsHandled == 1);
        CHECK(subsystem->stats().voicesStarted == 0);
        CHECK(subsystem->stats().listenerSeen);
        CHECK(subsystem->stats().oneShotsFinished == 0);
        CHECK(world.is_alive(speaker.value()));

        // Later frames keep retrying playOnStart silently and keep the listener published.
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(subsystem->stats().requestsHandled == 0);
        CHECK(subsystem->stats().listenerSeen);
        CHECK(app.context().audio->active_voice_count() == 0);
        app.shutdown();
    }

    TEST_CASE("audio_subsystem - Play waits once for the assigned clip and cancels stale requests") {
        using state = assets::asset_state;
        using request = audio::audio_playback_request;
        log_capture logs = {};
        assets::asset_slot loading = {};
        audio_fixture fixture = {};
        loading.id = fixture.clipId;
        loading.state = state::QUEUED;
        const auto speaker = fixture.add_source("bell", [&](audio::audio_source &source) {
            source.playOnStart = false;
            source.loop = true;
            source.clip = assets::asset_ref<audio::audio_clip>(fixture.clipId, &loading);
            source.playbackRequest = request::PLAY;
        });
        fixture.step();
        REQUIRE(fixture.subsystem->stats().requestsHandled == 1);
        REQUIRE_FALSE(fixture.source(speaker).isPlaying);
        loading.state = state::LOADING;
        fixture.step();
        loading.state = state::FINALISING;
        fixture.step();
        CHECK(fixture.subsystem->stats().requestsHandled == 0);
        CHECK_FALSE(fixture.source(speaker).isPlaying);

        bool cancelled = true;
        SUBCASE("complete the originally requested clip") {
            cancelled = false;
        }
        SUBCASE("Stop") {
            fixture.source(speaker).playbackRequest = request::STOP;
            fixture.step();
        }
        SUBCASE("a replacement clip then the old one again") {
            loading.id = core::uuid(14, 3);
            fixture.source(speaker).clip = assets::asset_ref<audio::audio_clip>(loading.id, &loading);
            fixture.step();
        }
        SUBCASE("a failed read followed by a repair") {
            loading.state = state::FAILED;
            fixture.step();
        }
        SUBCASE("removing the source before the clip is ready") {
            auto &world = *fixture.app.context().world;
            CONJURE_REQUIRE_OK(world.remove<audio::audio_source>(speaker));
            CONJURE_REQUIRE_OK(world.add<audio::audio_source>(speaker));
            fixture.source(speaker).playOnStart = false;
        }
        SUBCASE("the parent switched off") {
            auto &active = fixture.app.context().scenes->active();
            const auto parent = active.create_entity(core::string_id("parent"));
            CONJURE_REQUIRE_OK(parent);
            CONJURE_REQUIRE_OK(active.set_parent(speaker, parent.value()));
            CONJURE_REQUIRE_OK(active.set_enabled(parent.value(), false));
            fixture.step();
            CONJURE_REQUIRE_OK(active.set_enabled(parent.value(), true));
        }
        fixture.source(speaker).clip = fixture.clip.ref<audio::audio_clip>();
        fixture.step();
        CHECK(fixture.source(speaker).isPlaying == !cancelled);
        CHECK(fixture.subsystem->stats().voicesStarted == (cancelled ? 0u : 1u));
        fixture.step();
        CHECK(fixture.subsystem->stats().voicesStarted == 0);
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("audio_subsystem - Pause before Play on Start waits for Resume or Stop while loading") {
        using request = audio::audio_playback_request;
        assets::asset_slot loading = {};
        audio_fixture fixture = {};
        loading.id = fixture.clipId;
        loading.state = assets::asset_state::LOADING;
        const auto speaker = fixture.add_source("bell", [&](audio::audio_source &source) {
            source.loop = true;
            source.clip = assets::asset_ref<audio::audio_clip>(fixture.clipId, &loading);
            source.playOnStart = true;
            source.playbackRequest = request::PAUSE;
        });
        fixture.step();
        CHECK(fixture.subsystem->stats().requestsHandled == 1);
        CHECK_FALSE(fixture.source(speaker).handle.voice.is_valid());
        CHECK_FALSE(fixture.source(speaker).handle.started_once());
        fixture.source(speaker).clip = fixture.clip.ref<audio::audio_clip>();
        fixture.step();
        CHECK_FALSE(fixture.source(speaker).handle.voice.is_valid());
        CHECK(fixture.subsystem->stats().voicesStarted == 0);
        bool play = true;
        SUBCASE("resume") {}
        SUBCASE("stop then resume") {
            fixture.source(speaker).playbackRequest = request::STOP;
            fixture.step();
            play = false;
        }
        fixture.source(speaker).playbackRequest = request::RESUME;
        fixture.step();
        CHECK(fixture.source(speaker).isPlaying == play);
        CHECK(fixture.subsystem->stats().voicesStarted == (play ? 1u : 0u));
        fixture.step();
        CHECK(fixture.subsystem->stats().voicesStarted == 0);
    }

    TEST_CASE("audio_subsystem - #393 Pause keeps a pending Play silent until Resume") {
        using request = audio::audio_playback_request;
        assets::asset_slot loading = {};
        audio_fixture fixture = {};
        loading.id = fixture.clipId;
        loading.state = assets::asset_state::LOADING;
        const auto speaker = fixture.add_source("bell", [&](audio::audio_source &source) {
            source.loop = true;
            source.clip = assets::asset_ref<audio::audio_clip>(fixture.clipId, &loading);
            source.playbackRequest = request::PLAY;
        });
        fixture.step();
        fixture.source(speaker).playbackRequest = request::PAUSE;
        fixture.step();
        CHECK(fixture.subsystem->stats().requestsHandled == 1);
        CHECK_FALSE(fixture.source(speaker).handle.voice.is_valid());

        bool start = true;
        SUBCASE("ready while paused even with Play on Start") {
            fixture.source(speaker).clip = fixture.clip.ref<audio::audio_clip>();
            fixture.step();
            fixture.step();
            CHECK_FALSE(fixture.source(speaker).handle.voice.is_valid());
            CHECK(fixture.subsystem->stats().requestsHandled == 0);
            fixture.source(speaker).playbackRequest = request::RESUME;
        }
        SUBCASE("Resume before the clip arrives") {
            fixture.source(speaker).playbackRequest = request::RESUME;
            fixture.step();
            CHECK_FALSE(fixture.source(speaker).handle.voice.is_valid());
        }
        SUBCASE("another Play begins a fresh wait") {
            fixture.source(speaker).playbackRequest = request::PLAY;
            fixture.step();
        }
        SUBCASE("Stop cancels even a paused wait") {
            fixture.source(speaker).playbackRequest = request::STOP;
            fixture.step();
            fixture.source(speaker).playbackRequest = request::RESUME;
            start = false;
        }
        fixture.source(speaker).clip = fixture.clip.ref<audio::audio_clip>();
        fixture.step();
        CHECK(fixture.subsystem->stats().voicesStarted == (start ? 1u : 0u));
        CHECK(fixture.source(speaker).isPlaying == start);
        fixture.step();
        CHECK(fixture.subsystem->stats().voicesStarted == 0);
    }

    TEST_CASE("audio_subsystem - Pause belongs to an explicit pending Play without Play on Start") {
        using request = audio::audio_playback_request;
        assets::asset_slot loading = {};
        audio_fixture fixture = {};
        loading.id = fixture.clipId;
        loading.state = assets::asset_state::LOADING;
        const auto speaker = fixture.add_source("bell", [&](audio::audio_source &source) {
            source.playOnStart = false;
            source.loop = true;
            source.clip = assets::asset_ref<audio::audio_clip>(fixture.clipId, &loading);
            source.playbackRequest = request::PLAY;
        });
        fixture.step();
        fixture.source(speaker).playbackRequest = request::PAUSE;
        fixture.step();
        fixture.source(speaker).clip = fixture.clip.ref<audio::audio_clip>();
        fixture.step();
        CHECK(fixture.subsystem->stats().voicesStarted == 0);
        CHECK_FALSE(fixture.source(speaker).handle.voice.is_valid());
        fixture.source(speaker).playbackRequest = request::RESUME;
        fixture.step();
        CHECK(fixture.subsystem->stats().voicesStarted == 1);
        CHECK(fixture.source(speaker).isPlaying);
    }

    TEST_CASE("regression - code sweep F144 six hundred replayed component sounds never exhaust the voice table") {
        log_capture logs = {};
        audio_fixture fixture = {};
        audio::audio_engine &engine = *fixture.app.context().audio;
        const ecs::entity speaker = fixture.add_source("speaker", [](audio::audio_source &source) {
            source.playOnStart = false;
            source.loop = true;     // never ends by itself: only the replay can give the voice back
        });

        // Every PLAY replaces a voice that is still sounding. Each one used to stay in the engine's table (a
        // retained voice that was only stopped), so the 513th play found it full and started nothing.
        for (u32 replay = 0; replay < 600; ++replay) {
            CAPTURE(replay);
            fixture.source(speaker).playbackRequest = audio::audio_playback_request::PLAY;
            CONJURE_REQUIRE_OK(fixture.app.step_frame());
            REQUIRE(fixture.subsystem->stats().voicesStarted == 1);
            REQUIRE(engine.is_playing(fixture.source(speaker).handle.voice));
            REQUIRE(fixture.subsystem->owned_voice_count() == 1);
        }
        CHECK(engine.stats().voicesDropped == 0);
        // The replaced voices fade out and go: a handful may still be ramping down, never hundreds.
        for (u32 frame = 0; frame < 8; ++frame) {
            CONJURE_REQUIRE_OK(fixture.app.step_frame());
        }
        CHECK(engine.active_voice_count() == 1);
        CHECK(logs.count(core::log_level::WARN) == 0);
    }

    TEST_CASE("regression - code sweep F144 destroying an entity with a looping source releases its voice") {
        log_capture logs = {};
        audio_fixture fixture = {};
        audio::audio_engine &engine = *fixture.app.context().audio;
        ecs::world &world = *fixture.app.context().world;
        const auto looping = [](audio::audio_source &source) {
            source.loop = true;
        };
        const ecs::entity destroyed = fixture.add_source("destroyed", looping);
        const ecs::entity stripped = fixture.add_source("stripped", looping);
        const ecs::entity kept = fixture.add_source("kept", looping);
        CONJURE_REQUIRE_OK(fixture.app.step_frame());
        CONJURE_REQUIRE_OK(fixture.app.step_frame());
        const audio::voice_id destroyedVoice = fixture.source(destroyed).handle.voice;
        const audio::voice_id strippedVoice = fixture.source(stripped).handle.voice;
        const audio::voice_id keptVoice = fixture.source(kept).handle.voice;
        REQUIRE(engine.is_playing(destroyedVoice));
        REQUIRE(engine.is_playing(strippedVoice));
        REQUIRE(engine.is_playing(keptVoice));
        CHECK(fixture.subsystem->owned_voice_count() == 3);

        // The entity goes, or only its component: either way the loop must stop sounding and its entry in
        // the voice table must come back. It used to play on for ever.
        CONJURE_REQUIRE_OK(world.destroy_entity(destroyed));
        CONJURE_REQUIRE_OK(world.remove<audio::audio_source>(stripped));
        CHECK(fixture.subsystem->owned_voice_count() == 1);
        for (u32 frame = 0; frame < 8; ++frame) {
            CONJURE_REQUIRE_OK(fixture.app.step_frame());
        }
        CHECK_FALSE(engine.is_valid(destroyedVoice));
        CHECK_FALSE(engine.is_valid(strippedVoice));
        CHECK(engine.is_playing(keptVoice));
        CHECK(engine.active_voice_count() == 1);

        // world::clear is what a scene restore does to every entity at once.
        world.clear();
        CHECK(fixture.subsystem->owned_voice_count() == 0);
        for (u32 frame = 0; frame < 8; ++frame) {
            CONJURE_REQUIRE_OK(fixture.app.step_frame());
        }
        CHECK_FALSE(engine.is_valid(keptVoice));
        CHECK(engine.active_voice_count() == 0);
    }

    TEST_CASE("regression - #428 switching an emitter or its parent off gives back its voice and resets playback") {
        audio_fixture fixture = {};
        scene::scene &active = fixture.app.context().scenes->active();
        audio::audio_engine &engine = *fixture.app.context().audio;
        const auto parent = active.create_entity(core::string_id("parent"));
        CONJURE_REQUIRE_OK(parent);
        const ecs::entity speaker = fixture.add_source("speaker", [](audio::audio_source &source) {
            source.loop = true;
        });
        CONJURE_REQUIRE_OK(active.set_parent(speaker, parent.value()));
        ecs::entity toggle = speaker;
        SUBCASE("the object itself") {}
        SUBCASE("an ancestor") {
            toggle = parent.value();
        }

        CONJURE_REQUIRE_OK(fixture.app.step_frame());
        CONJURE_REQUIRE_OK(fixture.app.step_frame());
        const audio::voice_id first = fixture.source(speaker).handle.voice;
        const auto playing = engine.voice(first);
        REQUIRE(playing.has_value());
        CHECK(playing->cursorFrames > 0);

        CONJURE_REQUIRE_OK(active.set_enabled(toggle, false));
        CONJURE_REQUIRE_OK(fixture.app.step_frame());
        CHECK_FALSE(fixture.source(speaker).isPlaying);
        CHECK(fixture.source(speaker).handle == audio::source_handle{});
        CHECK(fixture.subsystem->owned_voice_count() == 0);
        CONJURE_REQUIRE_OK(fixture.app.step_frame());
        CHECK_FALSE(engine.is_valid(first));
        CHECK(engine.active_voice_count() == 0);

        CONJURE_REQUIRE_OK(active.set_enabled(toggle, true));
        CONJURE_REQUIRE_OK(fixture.app.step_frame());
        const audio::voice_id second = fixture.source(speaker).handle.voice;
        CHECK(second != first);
        const auto restarted = engine.voice(second);
        REQUIRE(restarted.has_value());
        CHECK(restarted->cursorFrames == 0);
        CHECK(fixture.source(speaker).isPlaying);

        // Both tags, then just the other one: removing one reason to be silent cannot restart the loop.
        CONJURE_REQUIRE_OK(active.set_enabled(parent.value(), false));
        CONJURE_REQUIRE_OK(active.set_enabled(speaker, false));
        CONJURE_REQUIRE_OK(fixture.app.step_frame());
        CONJURE_REQUIRE_OK(active.set_enabled(toggle, true));
        CONJURE_REQUIRE_OK(fixture.app.step_frame());
        CHECK_FALSE(fixture.source(speaker).isPlaying);
        CHECK(engine.active_voice_count() == 0);
    }

    TEST_CASE("regression - #428 a held start cannot replay a discarded request from a disabled subtree") {
        audio_fixture fixture = {};
        scene::scene &active = fixture.app.context().scenes->active();
        const auto parent = active.create_entity(core::string_id("Room"));
        CONJURE_REQUIRE_OK(parent);
        const ecs::entity speaker = fixture.add_source("Bell", [](audio::audio_source &source) {
            source.playOnStart = false;
            source.loop = true;
            source.playbackRequest = audio::audio_playback_request::PLAY;
        });
        CONJURE_REQUIRE_OK(active.set_parent(speaker, parent.value()));
        fixture.step();
        REQUIRE(fixture.source(speaker).isPlaying);
        CONJURE_REQUIRE_OK(active.set_enabled(parent.value(), false));
        fixture.app.context().audioStartsHeld = true;
        fixture.source(speaker).playbackRequest = audio::audio_playback_request::PLAY;
        log_capture logs = {};
        fixture.step(2);
        CHECK(count_warnings(logs, "'Bell' is asked to play") == 1);
        CHECK(fixture.source(speaker).playbackRequest == audio::audio_playback_request::NONE);
        CHECK_FALSE(fixture.source(speaker).isPlaying);
        CONJURE_REQUIRE_OK(active.set_enabled(parent.value(), true));
        fixture.app.context().audioStartsHeld = false;
        fixture.step();
        CHECK_FALSE(fixture.source(speaker).isPlaying);
        fixture.source(speaker).playbackRequest = audio::audio_playback_request::PLAY;
        fixture.step();
        CHECK(fixture.source(speaker).isPlaying);
    }

    TEST_CASE("regression - #428 dropped requests are tracked by object even after a rename or a scene change") {
        audio_fixture fixture = {};
        scene::scene &active = fixture.app.context().scenes->active();
        const auto addOff = [&]() {
            const ecs::entity entity = fixture.add_source("Bell", [](audio::audio_source &source) {
                source.playOnStart = false;
            });
            CONJURE_REQUIRE_OK(active.set_enabled(entity, false));
            return entity;
        };
        const ecs::entity first = addOff();
        log_capture logs = {};
        const auto request = [&](ecs::entity entity) {
            fixture.source(entity).playbackRequest = audio::audio_playback_request::PLAY;
            fixture.step();
            CHECK(fixture.subsystem->stats().requestsHandled == 0);
            CHECK(fixture.source(entity).playbackRequest == audio::audio_playback_request::NONE);
            CHECK_FALSE(fixture.source(entity).isPlaying);
        };
        request(first);
        CHECK(count_warnings(logs, "'Bell' is asked to play") == 1);
        SUBCASE("a rename keeps the interval and a new interval uses the current fallback name") {
            CONJURE_REQUIRE_OK(active.set_name(first, {}));
            request(first);
            CHECK(count_warnings(logs, "is asked to play") == 1);
            CONJURE_REQUIRE_OK(active.set_enabled(first, true));
            fixture.step();
            CONJURE_REQUIRE_OK(active.set_enabled(first, false));
            request(first);
            CHECK(count_warnings(logs, "'entity " + std::to_string(first.index) + "' is asked to play") == 1);
        }
        SUBCASE("objects with matching names are independent") {
            const ecs::entity second = addOff();
            request(second);
            request(first);
            CHECK(count_warnings(logs, "'Bell' is asked to play") == 2);
        }
        SUBCASE("replacing the scene can reuse a slot") {
            active.clear();
            const ecs::entity replacement = addOff();
            REQUIRE(replacement.index == first.index);
            REQUIRE(replacement.generation != first.generation);
            request(replacement);
            CHECK(count_warnings(logs, "'Bell' is asked to play") == 2);
            request(replacement);
            CHECK(count_warnings(logs, "'Bell' is asked to play") == 2);
        }
    }

    TEST_CASE("regression - #428 switching off keeps a one-shot entity and rearms even a finished sound") {
        audio_fixture fixture = {};
        scene::scene &active = fixture.app.context().scenes->active();
        const ecs::entity once = fixture.add_source("once", [](audio::audio_source &source) {
            source.oneShot = true;
        });
        const ecs::entity plain = fixture.add_source("plain", [](audio::audio_source &) {});
        CONJURE_REQUIRE_OK(fixture.app.step_frame());
        REQUIRE(fixture.source(once).isPlaying);
        CONJURE_REQUIRE_OK(active.set_enabled(once, false));
        for (u32 frame = 0; frame < 10; ++frame) {
            CAPTURE(frame);
            CONJURE_REQUIRE_OK(fixture.app.step_frame());
        }
        REQUIRE(fixture.app.context().world->is_alive(once));
        CHECK_FALSE(fixture.source(once).isPlaying);
        CHECK_FALSE(fixture.source(plain).isPlaying);
        CHECK(fixture.source(plain).handle.started_once());
        CONJURE_REQUIRE_OK(active.set_enabled(plain, false));
        CONJURE_REQUIRE_OK(fixture.app.step_frame());
        CONJURE_REQUIRE_OK(active.set_enabled(plain, true));
        CONJURE_REQUIRE_OK(active.set_enabled(once, true));
        CONJURE_REQUIRE_OK(fixture.app.step_frame());
        CHECK(fixture.source(plain).isPlaying);
        CHECK(fixture.source(once).isPlaying);
    }

    TEST_CASE("regression - #428 a source saved off starts only when its object is switched on") {
        audio_fixture fixture = {};
        scene::scene_manager &scenes = *fixture.app.context().scenes;
        const ecs::entity speaker = fixture.add_source("speaker", [](audio::audio_source &) {});
        CONJURE_REQUIRE_OK(scenes.active().set_enabled(speaker, false));
        core::vfs::memory_file_system files = {};
        CONJURE_REQUIRE_OK(scene::scene_serializer::save_scene_file(scenes.active(), files, "silent.scene.json"));
        CONJURE_REQUIRE_OK(scenes.load_file(files, "silent.scene.json"));
        const ecs::entity loaded = scenes.active().find_path("speaker");
        REQUIRE_FALSE(loaded.is_null());
        CONJURE_REQUIRE_OK(fixture.app.step_frame());
        CHECK_FALSE(fixture.source(loaded).isPlaying);
        CHECK(fixture.subsystem->owned_voice_count() == 0);
        CONJURE_REQUIRE_OK(scenes.active().set_enabled(loaded, true));
        CONJURE_REQUIRE_OK(fixture.app.step_frame());
        CHECK(fixture.source(loaded).isPlaying);
    }

    TEST_CASE("regression - #428 the first listener on an enabled object hears the scene") {
        audio_fixture fixture = {};
        scene::scene &active = fixture.app.context().scenes->active();
        const auto parent = active.create_entity(core::string_id("parent"));
        CONJURE_REQUIRE_OK(parent);
        const ecs::entity first = fixture.add_listener("first", 0.25f);
        ecs::entity toggle = first;
        SUBCASE("the listener itself") {}
        SUBCASE("the listener's parent") {
            CONJURE_REQUIRE_OK(active.set_parent(first, parent.value()));
            toggle = parent.value();
        }
        // Create the off archetype before adding the fallback so iteration reaches it first.
        CONJURE_REQUIRE_OK(active.set_enabled(toggle, false));
        const ecs::entity second = fixture.add_listener("second", 0.75f);
        CONJURE_REQUIRE_OK(active.set_tag(second, core::string_id("fallback")));
        CONJURE_REQUIRE_OK(fixture.app.step_frame());
        CHECK(fixture.subsystem->stats().listenerSeen);
        CHECK(fixture.app.context().audio->listener().gain == 0.75f);
        CONJURE_REQUIRE_OK(active.set_enabled(second, false));
        CONJURE_REQUIRE_OK(fixture.app.step_frame());
        CHECK_FALSE(fixture.subsystem->stats().listenerSeen);
        CONJURE_REQUIRE_OK(active.set_enabled(toggle, true));
        CONJURE_REQUIRE_OK(fixture.app.step_frame());
        CHECK(fixture.app.context().audio->listener().gain == 0.25f);
    }

    TEST_CASE("regression - #428 no active listener silences music and one-shots from the first block") {
        audio_fixture fixture = {};
        audio::audio_engine &engine = *fixture.app.context().audio;
        scene::scene &active = fixture.app.context().scenes->active();
        auto &backend = CONJURE_REQUIRE_NOT_NULL(engine.null_backend_instance());
        const ecs::entity ears = fixture.add_listener("ears", 0.5f);
        auto &world = *fixture.app.context().world;
        SUBCASE("inactive listener") {
            const auto id = world.registry().id_of<audio::audio_listener>();
            CONJURE_REQUIRE_OK(world.set_component_enabled(ears, id, false));
        }
        SUBCASE("disabled object") {
            CONJURE_REQUIRE_OK(active.set_enabled(ears, false));
        }
        SUBCASE("disabled parent") {
            const auto parent = active.create_entity(core::string_id("parent"));
            CONJURE_REQUIRE_OK(parent);
            CONJURE_REQUIRE_OK(active.set_parent(ears, parent.value()));
            CONJURE_REQUIRE_OK(active.set_enabled(parent.value(), false));
        }
        const ecs::entity music = fixture.add_source("music", [](audio::audio_source &source) {
            source.loop = true;
        });
        const ecs::entity once = fixture.add_source("once", [](audio::audio_source &source) {
            source.oneShot = true;
            source.spatial = true;
        });
        log_capture logs = {};
        CONJURE_REQUIRE_OK(fixture.app.step_frame());
        CHECK_FALSE(fixture.subsystem->stats().listenerSeen);
        CHECK(engine.listener().gain == 0.0f);
        CHECK(fixture.source(music).isPlaying);
        CHECK(fixture.source(once).isPlaying);
        // PlayOneShot bypasses components. It too must start silent, without changing the master group.
        const auto master = engine.group(audio::MASTER_GROUP);
        REQUIRE(master.has_value());
        CHECK(master->gain == 1.0f);
        const auto direct = engine.play(fixture.source(music).clip);
        CONJURE_REQUIRE_OK(direct);
        backend.set_capture_frames(4800);
        CONJURE_REQUIRE_OK(fixture.app.step_frame());
        CHECK(engine.is_playing(direct.value()));
        CHECK(fixture.captured_silence());
        for (u32 frame = 0; frame < 8; ++frame) {
            CAPTURE(frame);
            CONJURE_REQUIRE_OK(fixture.app.step_frame());
        }
        CHECK(fixture.captured_silence());
        CHECK_FALSE(world.is_alive(once));
        CHECK_FALSE(engine.is_valid(direct.value()));
        CHECK(logs.count(core::log_level::WARN) == 1);
        CHECK(logs.contains(core::log_level::WARN, "listener"));

        const ecs::entity fallback = fixture.add_listener("fallback", 0.75f);
        CONJURE_REQUIRE_OK(fixture.app.step_frame());
        CHECK(engine.listener().gain == 0.75f);
        CONJURE_REQUIRE_OK(fixture.app.step_frame());
        CHECK_FALSE(fixture.captured_silence());
        CONJURE_REQUIRE_OK(active.set_enabled(fallback, false));
        CONJURE_REQUIRE_OK(fixture.app.step_frame());
        CHECK(engine.listener().gain == 0.0f);
        CHECK(logs.count(core::log_level::WARN) == 2);
    }

    TEST_CASE("regression - #428 a live direct one-shot fades out and back in with the last listener") {
        audio_fixture fixture = {};
        audio::audio_engine &engine = *fixture.app.context().audio;
        auto &backend = CONJURE_REQUIRE_NOT_NULL(engine.null_backend_instance());
        const ecs::entity ears = fixture.add_listener("ears", 0.75f);
        CONJURE_REQUIRE_OK(fixture.app.step_frame());
        const auto clip = fixture.app.context().assets->bind<audio::audio_clip>(fixture.clipId);
        // At half pitch the one-shot lasts twelve renders, long enough to hear the same voice return.
        const auto direct = engine.play(clip, audio::play_params{.pitch = 0.5f});
        CONJURE_REQUIRE_OK(direct);
        backend.set_capture_frames(800);
        CONJURE_REQUIRE_OK(fixture.app.step_frame());
        REQUIRE_FALSE(fixture.captured_silence());

        bool deactivate = false;
        SUBCASE("switch the object") {}
        SUBCASE("switch the listener component") {
            deactivate = true;
        }
        const auto toggle = [&](bool enabled) {
            if (deactivate) {
                auto &world = *fixture.app.context().world;
                const auto id = world.registry().id_of<audio::audio_listener>();
                CONJURE_REQUIRE_OK(world.set_component_enabled(ears, id, enabled));
            } else {
                CONJURE_REQUIRE_OK(fixture.app.context().scenes->active().set_enabled(ears, enabled));
            }
            CONJURE_REQUIRE_OK(fixture.app.step_frame());
            CHECK(engine.listener().gain == (enabled ? 0.75f : 0.0f));
        };
        const auto render = [&] {
            const u64 before = backend.stats().framesRendered;
            CONJURE_REQUIRE_OK(fixture.app.step_frame());
            REQUIRE(backend.stats().framesRendered == before + 800);
            REQUIRE(backend.captured().size() == 800 * audio::MIX_CHANNELS);
            CHECK(engine.is_playing(direct.value()));
        };
        toggle(false);
        // A direct voice has no component to resend its gain. The first update after the muting
        // SYNC may render at full gain before it queues the fade. The second starts with the
        // 5 ms fade and ends silent. Every sample from the third update onwards must be zero.
        render();
        const bool wasAudible = !fixture.captured_silence();
        render();
        const auto fade = backend.captured().first(240 * audio::MIX_CHANNELS);
        const auto tail = backend.captured().subspan(fade.size());
        if (wasAudible) {
            CHECK(std::any_of(fade.begin(), fade.end(), [](f32 sample) {
                return sample != 0.0f;
            }));
        }
        CHECK(std::all_of(tail.begin(), tail.end(), [](f32 sample) {
            return sample == 0.0f;
        }));
        render();
        CHECK(fixture.captured_silence());
        render();
        CHECK(fixture.captured_silence());
        toggle(true);
        render();
        render();
        CHECK_FALSE(fixture.captured_silence());
    }

    TEST_CASE("regression - #428 a direct one-shot crosses zero even below the gain change threshold") {
        audio_fixture fixture = {};
        auto &engine = *fixture.app.context().audio;
        auto &backend = CONJURE_REQUIRE_NOT_NULL(engine.null_backend_instance());
        auto &active = fixture.app.context().scenes->active();
        const ecs::entity ears = fixture.add_listener("ears", 1.0f);
        // Start each direction independently. Missing the mute must not make a missing restore pass.
        bool startMuted = false;
        SUBCASE("quiet to silent") {}
        SUBCASE("silent to quiet") {
            startMuted = true;
            CONJURE_REQUIRE_OK(active.set_enabled(ears, false));
        }
        CONJURE_REQUIRE_OK(fixture.app.step_frame());
        const auto clip = fixture.app.context().assets->bind<audio::audio_clip>(fixture.clipId);
        const auto direct = engine.play(clip, audio::play_params{.volume = 0.00005f});
        CONJURE_REQUIRE_OK(direct);
        backend.set_capture_frames(800);
        const auto render = [&] {
            const u64 before = backend.stats().framesRendered;
            CONJURE_REQUIRE_OK(fixture.app.step_frame());
            REQUIRE(backend.stats().framesRendered == before + 800);
            REQUIRE(backend.captured().size() == 800 * audio::MIX_CHANNELS);
            REQUIRE(engine.is_playing(direct.value()));
        };
        render();
        REQUIRE(fixture.captured_silence() == startMuted);
        const bool enable = startMuted;
        CONJURE_REQUIRE_OK(active.set_enabled(ears, enable));
        render();   // SYNC publishes the changed listener after this render.
        CHECK(engine.listener().gain == (enable ? 1.0f : 0.0f));
        render();   // First update after SYNC can still render the previous gain in full.
        render();   // The second starts with the 240-frame fade and ends at the new gain.
        const auto tail = backend.captured().subspan(240 * audio::MIX_CHANNELS);
        const bool silent = std::all_of(tail.begin(), tail.end(), [](f32 sample) {
            return sample == 0.0f;
        });
        CHECK(silent == !enable);
        render();   // From the third update onward the muted voice contributes only zeros.
        CHECK(fixture.captured_silence() == !enable);
    }

    TEST_CASE("regression - #428 losing the last inactive listener restores a scene with no listener") {
        audio_fixture fixture = {};
        scene::scene_manager &scenes = *fixture.app.context().scenes;
        audio::audio_engine &engine = *fixture.app.context().audio;
        auto &backend = CONJURE_REQUIRE_NOT_NULL(engine.null_backend_instance());
        backend.set_capture_frames(256);
        const audio::listener_state original = {.position = math::vec3(3.0f, 0.0f, -1.0f), .gain = 0.375f};
        engine.set_listener(original);
        core::vfs::memory_file_system files = {};
        CONJURE_REQUIRE_OK(scene::scene_serializer::save_scene_file(scenes.active(), files, "empty.scene.json"));
        const auto edit = scene::capture(scenes.active());
        CONJURE_REQUIRE_OK(edit);
        const ecs::entity music = fixture.add_source("music", [](audio::audio_source &source) {
            source.loop = true;
        });
        CONJURE_REQUIRE_OK(fixture.app.step_frame());
        CONJURE_REQUIRE_OK(fixture.app.step_frame());
        CHECK(engine.listener() == original);
        REQUIRE(fixture.source(music).isPlaying);
        CHECK_FALSE(fixture.captured_silence());
        const ecs::entity ears = fixture.add_listener("ears", 1.0f);
        CONJURE_REQUIRE_OK(scenes.active().set_enabled(ears, false));
        CONJURE_REQUIRE_OK(fixture.app.step_frame());
        CONJURE_REQUIRE_OK(fixture.app.step_frame());
        CHECK(fixture.captured_silence());
        CHECK(engine.listener().gain == 0.0f);

        SUBCASE("the last listener is destroyed") {
            CONJURE_REQUIRE_OK(scenes.active().destroy_now(ears));
        }
        SUBCASE("a scene without listeners replaces this one") {
            CONJURE_REQUIRE_OK(scenes.load_file(files, "empty.scene.json"));
        }
        SUBCASE("Stop restores the edit snapshot and holds starts") {
            fixture.app.context().audioStartsHeld = true;
            fixture.app.set_simulation_mode(simulation_mode::PAUSED);
            CONJURE_REQUIRE_OK(scene::restore(scenes.active(), edit.value()));
            engine.stop_all();
        }
        CONJURE_REQUIRE_OK(fixture.app.step_frame());
        CHECK(engine.listener() == original);
        CHECK_FALSE(fixture.subsystem->stats().listenerSeen);
        const auto direct = engine.play(fixture.app.context().assets->bind<audio::audio_clip>(fixture.clipId));
        CONJURE_REQUIRE_OK(direct);
        CONJURE_REQUIRE_OK(fixture.app.step_frame());
        CHECK_FALSE(fixture.captured_silence());
    }

    TEST_CASE("regression - #428 a paused game with a disabled listener stays muted through resume") {
        audio_fixture fixture = {};
        auto &context = fixture.app.context();
        auto &backend = CONJURE_REQUIRE_NOT_NULL(context.audio->null_backend_instance());
        const ecs::entity ears = fixture.add_listener("ears");
        fixture.enable<audio::audio_listener>(ears, false);
        const ecs::entity music = fixture.add_source("music", [](audio::audio_source &source) {
            source.loop = true;
        });
        log_capture logs = {};
        context.audioStartsHeld = true;
        fixture.app.set_simulation_mode(simulation_mode::PAUSED);
        fixture.step();
        CHECK(context.audio->listener().gain == 0.0f);
        CHECK(count_warnings(logs, SILENCE) == 0);
        backend.set_capture_frames(800);
        for (const bool paused : {false, true, false}) {
            CAPTURE(paused);
            context.audioStartsHeld = paused;
            fixture.app.set_simulation_mode(paused ? simulation_mode::PAUSED : simulation_mode::RUNNING);
            context.audio->set_paused(paused);
            for (u32 frame = 0; frame < 2; ++frame) {
                const u64 before = backend.stats().framesRendered;
                fixture.step();
                REQUIRE(backend.stats().framesRendered == before + 800);
                CHECK(fixture.captured_silence());
                CHECK(context.audio->listener().gain == 0.0f);
            }
            CHECK(count_warnings(logs, SILENCE) == 1);
        }
        CHECK(fixture.source(music).isPlaying);
    }

    TEST_CASE("regression - #403 the mixer hears a spatial source pass the listener at the drawn positions") {
        engine_config config = doppler_config();
        SUBCASE("normal strength") {}
        SUBCASE("a faster speed of sound and double strength") {
            config.audio.speedOfSound = 240.0f;
            config.audio.dopplerFactor = 2.0f;
        }
        SUBCASE("zero disables the effect") {
            config.audio.dopplerFactor = 0.0f;
        }
        audio_fixture fixture(config);
        const ecs::entity speaker = fixture.moving_source();
        const ecs::entity ears = fixture.add_listener("ears", 1.0f);
        fixture.draw_at(ears, 0.0f);
        fixture.draw_at(speaker, 1.0f);
        CONJURE_REQUIRE_OK(fixture.app.step_frame());
        CHECK(fixture.mixer_step() == doctest::Approx(1.0));

        // Half a metre in 1/60 s towards the listener, then one metre through and past it.
        const f64 speed = static_cast<f64>(config.audio.speedOfSound);
        const f64 factor = static_cast<f64>(config.audio.dopplerFactor);
        fixture.draw_at(speaker, 0.5f);
        CONJURE_REQUIRE_OK(fixture.app.step_frame());
        CHECK(fixture.mixer_step() == doctest::Approx(std::pow(speed / (speed - 30.0), factor)));
        fixture.draw_at(speaker, -0.5f);
        CONJURE_REQUIRE_OK(fixture.app.step_frame());
        CHECK(fixture.mixer_step() == doctest::Approx(std::pow(speed / (speed + 60.0), factor)));

        // Now only the listener approaches the source, at 15 m/s.
        fixture.draw_at(ears, -0.25f);
        CONJURE_REQUIRE_OK(fixture.app.step_frame());
        CHECK(fixture.app.context().audio->listener().position.x == doctest::Approx(-0.25));
        CHECK(fixture.mixer_step() == doctest::Approx(std::pow((speed + 15.0) / speed, factor)));
        CONJURE_REQUIRE_OK(fixture.app.step_frame());
        CHECK(fixture.mixer_step() == doctest::Approx(1.0));
    }

    TEST_CASE("regression - #403 ordinary frames render the pass, jump and paused pitch in order") {
        audio_fixture fixture(doppler_config());
        const ecs::entity speaker = fixture.moving_source();
        const ecs::entity ears = fixture.add_listener("ears", 1.0f);
        fixture.draw_at(ears, 0.0f);
        fixture.draw_at(speaker, 1.0f);
        CONJURE_REQUIRE_OK(fixture.app.step_frame());

        // SYNC submits positions. The next frame begins by rendering, then runs the spatial pass,
        // so that pass's pitch is heard in the following frame. No extra mixer updates here.
        const auto frame = [&](f32 x, f64 expectedStep) {
            CAPTURE(x);
            const auto &backend = CONJURE_REQUIRE_NOT_NULL(fixture.app.context().audio->null_backend_instance());
            const u64 before = backend.stats().framesRendered;
            fixture.draw_at(speaker, x);
            CONJURE_REQUIRE_OK(fixture.app.step_frame());
            CHECK(backend.stats().framesRendered == before + 800);
            CHECK(fixture.rendered_step() == doctest::Approx(expectedStep));
        };
        frame(0.5f, 1.0);
        frame(-0.5f, 1.0);
        frame(20.0f, 120.0 / 90.0);
        frame(19.5f, 120.0 / 180.0);
        fixture.app.set_simulation_mode(simulation_mode::PAUSED);
        frame(19.0f, 1.0);
        frame(18.0f, 120.0 / 90.0);
        frame(17.0f, 120.0 / 90.0);
        fixture.app.set_simulation_mode(simulation_mode::RUNNING);
        frame(16.0f, 120.0 / 90.0);
        frame(16.5f, 120.0 / 90.0);
        frame(16.5f, 1.0);
        frame(16.5f, 120.0 / 150.0);
    }

    TEST_CASE("regression - #403 a teleport resets Doppler and the next move uses the new position") {
        audio_fixture fixture(doppler_config());
        const ecs::entity speaker = fixture.moving_source();
        const ecs::entity ears = fixture.add_listener("ears", 0.75f);
        fixture.draw_at(ears, 0.0f);
        fixture.draw_at(speaker, 2.0f);
        CONJURE_REQUIRE_OK(fixture.app.step_frame());
        fixture.draw_at(speaker, 1002.0f);
        CONJURE_REQUIRE_OK(fixture.app.step_frame());
        CHECK(fixture.mixer_step() == doctest::Approx(1.0));
        fixture.draw_at(ears, 1000.0f);
        CONJURE_REQUIRE_OK(fixture.app.step_frame());
        CHECK(fixture.mixer_step() == doctest::Approx(1.0));
        fixture.draw_at(speaker, 1001.5f);
        fixture.draw_at(ears, 1000.25f);
        CONJURE_REQUIRE_OK(fixture.app.step_frame());
        CHECK(fixture.mixer_step() == doctest::Approx(135.0 / 90.0));

        scene::scene &active = fixture.app.context().scenes->active();
        SUBCASE("switch listeners") {
            CONJURE_REQUIRE_OK(active.set_enabled(ears, false));
            const ecs::entity other = fixture.add_listener("other", 1.0f);
            fixture.draw_at(other, 1000.75f);
        }
        SUBCASE("no listener remains") {
            CONJURE_REQUIRE_OK(active.destroy_now(ears));
        }
        SUBCASE("a new voice on the same entity") {
            fixture.source(speaker).playbackRequest = audio::audio_playback_request::PLAY;
            fixture.draw_at(speaker, 1001.0f);
        }
        SUBCASE("motion while spatial sound is off is not a single frame's movement") {
            fixture.source(speaker).spatial = false;
            fixture.draw_at(speaker, 1001.0f);
            CONJURE_REQUIRE_OK(fixture.app.step_frame());
            CHECK(fixture.mixer_step() == doctest::Approx(1.0));
            fixture.source(speaker).spatial = true;
        }
        SUBCASE("a new scene can reuse the old indices") {
            active.clear();
            const ecs::entity replacement = fixture.moving_source();
            const ecs::entity other = fixture.add_listener("other", 1.0f);
            fixture.draw_at(replacement, 1001.0f);
            fixture.draw_at(other, 1000.75f);
        }
        CONJURE_REQUIRE_OK(fixture.app.step_frame());
        CHECK(fixture.app.context().audio->listener().velocity.x == doctest::Approx(0.0));
        CHECK(fixture.mixer_step() == doctest::Approx(1.0));
    }

    TEST_CASE("regression - #403 at time scale zero listener and source positions still change distance gain") {
        audio_fixture fixture(doppler_config());
        audio::audio_engine &engine = *fixture.app.context().audio;
        const auto &backend = CONJURE_REQUIRE_NOT_NULL(engine.null_backend_instance());
        const ecs::entity speaker = fixture.moving_source();
        fixture.source(speaker).attenuation = audio::attenuation_model::INVERSE;
        const ecs::entity ears = fixture.add_listener("ears", 1.0f);

        // With unit minimum distance and rolloff the gain is 1 / distance. Publish the spatial
        // pass for this SYNC without rendering a sample or advancing the scene another frame.
        const auto checkDistance = [&](f32 listenerX, f32 sourceX, f64 expectedGain) {
            fixture.draw_at(ears, listenerX);
            fixture.draw_at(speaker, sourceX);
            CONJURE_REQUIRE_OK(fixture.app.step_frame());
            CHECK(engine.listener().position.x == listenerX);
            const u64 rendered = backend.stats().framesRendered;
            engine.update(0.0f);
            CHECK(backend.stats().framesRendered == rendered);
            const auto voice = engine.voice(fixture.source(speaker).handle.voice);
            REQUIRE(voice.has_value());
            CHECK(voice->effectiveGain == doctest::Approx(expectedGain));
        };
        checkDistance(0.0f, 4.0f, 0.25);
        fixture.app.set_time_scale(0.0f);
        checkDistance(2.0f, 4.0f, 0.5);
        checkDistance(2.0f, 3.0f, 1.0);
    }

    TEST_CASE("regression - #403 pause holds the pitch and resume does not measure a move made while paused") {
        audio_fixture fixture(doppler_config());
        const ecs::entity speaker = fixture.moving_source();
        const ecs::entity ears = fixture.add_listener("ears", 1.0f);
        fixture.draw_at(speaker, 4.0f);
        fixture.draw_at(ears, 0.0f);
        CONJURE_REQUIRE_OK(fixture.app.step_frame());
        fixture.draw_at(speaker, 3.5f);
        fixture.draw_at(ears, 0.25f);
        CONJURE_REQUIRE_OK(fixture.app.step_frame());
        const f64 playing = fixture.mixer_step();
        CHECK(playing == doctest::Approx(135.0 / 90.0));
        SUBCASE("simulation paused") {
            fixture.app.set_simulation_mode(simulation_mode::PAUSED);
        }
        SUBCASE("time scale zero") {
            fixture.app.set_time_scale(0.0f);
        }
        fixture.draw_at(speaker, 3.0f);
        fixture.draw_at(ears, 0.75f);
        CONJURE_REQUIRE_OK(fixture.app.step_frame());
        CONJURE_REQUIRE_OK(fixture.app.step_frame());
        CHECK(fixture.mixer_step() == doctest::Approx(playing));
        fixture.app.set_simulation_mode(simulation_mode::RUNNING);
        fixture.app.set_time_scale(1.0f);
        CONJURE_REQUIRE_OK(fixture.app.step_frame());
        CHECK(fixture.mixer_step() == doctest::Approx(1.0));
        fixture.draw_at(speaker, 3.5f);
        CONJURE_REQUIRE_OK(fixture.app.step_frame());
        CHECK(fixture.mixer_step() == doctest::Approx(120.0 / 150.0));
    }

    TEST_CASE("regression - #403 returning sources and listeners start with a fresh Doppler sample") {
        audio_fixture fixture(doppler_config());
        const ecs::entity speaker = fixture.moving_source();
        const ecs::entity ears = fixture.add_listener("ears");
        auto &active = fixture.app.context().scenes->active();
        bool source = false;
        bool component = false;
        SUBCASE("the source's parent") {
            source = true;
        }
        SUBCASE("the listener's parent") {}
        SUBCASE("the source component") {
            source = true;
            component = true;
        }
        SUBCASE("the listener component") {
            component = true;
        }
        const ecs::entity target = source ? speaker : ears;
        const auto parent = active.create_entity(core::string_id("Room"));
        CONJURE_REQUIRE_OK(parent);
        CONJURE_REQUIRE_OK(active.set_parent(target, parent.value()));
        fixture.draw_at(speaker, 4.0f);
        fixture.draw_at(ears, 0.0f);
        fixture.step();
        fixture.draw_at(speaker, 3.5f);
        fixture.draw_at(ears, 0.25f);
        fixture.step();
        REQUIRE(fixture.mixer_step() == doctest::Approx(135.0 / 90.0));

        const auto switched = [&](bool on) {
            if (!component) {
                CONJURE_REQUIRE_OK(active.set_enabled(parent.value(), on));
            } else if (source) {
                fixture.enable<audio::audio_source>(target, on);
            } else {
                fixture.enable<audio::audio_listener>(target, on);
            }
            fixture.step();
        };
        switched(false);
        CHECK(fixture.source(speaker).isPlaying == !source);
        CHECK(fixture.subsystem->stats().listenerSeen == source);
        CHECK(fixture.app.context().audio->listener().velocity.x == 0.0f);
        fixture.draw_at(target, source ? 3.0f : 0.5f);
        switched(true);
        REQUIRE(fixture.source(speaker).isPlaying);
        CHECK(fixture.app.context().audio->listener().velocity.x == 0.0f);
        CHECK(fixture.mixer_step() == doctest::Approx(1.0));
        fixture.draw_at(target, source ? 2.5f : 0.75f);
        fixture.step();
        CHECK(fixture.mixer_step() == doctest::Approx(source ? 120.0 / 90.0 : 135.0 / 120.0));
    }

    TEST_CASE("audio_subsystem - a game that pauses its simulation still starts sounds") {
        audio_fixture fixture = {};
        fixture.app.set_simulation_mode(simulation_mode::PAUSED);
        const ecs::entity click = fixture.add_source("click", [](audio::audio_source &source) {
            source.playOnStart = false;
            source.loop = true;
            source.playbackRequest = audio::audio_playback_request::PLAY;
        });
        const ecs::entity music = fixture.add_source("pause music", [](audio::audio_source &source) {
            source.loop = true;
        });
        CONJURE_REQUIRE_OK(fixture.app.step_frame());
        CHECK(fixture.source(click).isPlaying);
        CHECK(fixture.source(music).isPlaying);
    }

    TEST_CASE("audio_subsystem - no source starts while the starts are held, and it does once they are let go") {
        audio_fixture fixture = {};
        audio::audio_engine &engine = *fixture.app.context().audio;
        fixture.app.context().audioStartsHeld = true;
        const ecs::entity starts = fixture.add_source("starts", [](audio::audio_source &source) {
            source.loop = true;
        });
        const ecs::entity asked = fixture.add_source("asked", [](audio::audio_source &source) {
            source.loop = true;
            source.playOnStart = false;
            source.playbackRequest = audio::audio_playback_request::PLAY;
        });
        for (int frame = 0; frame < 3; ++frame) {
            CONJURE_REQUIRE_OK(fixture.app.step_frame());
            CHECK(fixture.subsystem->stats().voicesStarted == 0);
            CHECK(engine.active_voice_count() == 0);
        }
        // The request waits, it is not lost.
        CHECK(fixture.source(asked).playbackRequest == audio::audio_playback_request::PLAY);
        CHECK_FALSE(fixture.source(starts).isPlaying);
        fixture.app.context().audioStartsHeld = false;
        CONJURE_REQUIRE_OK(fixture.app.step_frame());
        CHECK(fixture.subsystem->stats().voicesStarted == 2);
        CHECK(fixture.source(asked).playbackRequest == audio::audio_playback_request::NONE);
        CHECK(fixture.source(starts).isPlaying);
        // Held again, what plays stays, and a request to stop is still taken.
        fixture.app.context().audioStartsHeld = true;
        fixture.source(asked).playbackRequest = audio::audio_playback_request::STOP;
        CONJURE_REQUIRE_OK(fixture.app.step_frame());
        CHECK(fixture.source(asked).playbackRequest == audio::audio_playback_request::NONE);
        CHECK(fixture.source(starts).isPlaying);
        CHECK(fixture.subsystem->owned_voice_count() >= 1);
    }

    TEST_CASE("audio_subsystem - a finished voice is given back and a one-shot source takes its entity with it") {
        log_capture logs = {};
        audio_fixture fixture = {};
        audio::audio_engine &engine = *fixture.app.context().audio;
        ecs::world &world = *fixture.app.context().world;
        const ecs::entity once = fixture.add_source("once", [](audio::audio_source &source) {
            source.oneShot = true;
        });
        const ecs::entity plain = fixture.add_source("plain", [](audio::audio_source &) {});
        CONJURE_REQUIRE_OK(fixture.app.step_frame());
        const audio::voice_id onceVoice = fixture.source(once).handle.voice;
        const audio::voice_id plainVoice = fixture.source(plain).handle.voice;
        REQUIRE(engine.is_valid(onceVoice));
        REQUIRE(engine.is_valid(plainVoice));

        // The clip lasts 0.1 s: well within these frames both voices end.
        for (u32 frame = 0; frame < 30; ++frame) {
            CONJURE_REQUIRE_OK(fixture.app.step_frame());
        }
        CHECK_FALSE(world.is_alive(once));
        CHECK_FALSE(engine.is_valid(onceVoice));
        // The plain source stays, stopped, with no voice and nothing left in the engine's table for it.
        REQUIRE(world.is_alive(plain));
        CHECK_FALSE(fixture.source(plain).isPlaying);
        CHECK_FALSE(fixture.source(plain).handle.voice.is_valid());
        CHECK(fixture.source(plain).handle.started_once());
        CHECK_FALSE(engine.is_valid(plainVoice));
        CHECK(fixture.subsystem->owned_voice_count() == 0);
        // playOnStart was consumed: the source does not start again by itself.
        CONJURE_REQUIRE_OK(fixture.app.step_frame());
        CHECK(fixture.subsystem->stats().voicesStarted == 0);
    }

    TEST_CASE("regression - #408 a one-shot whose voice was stolen is cleaned up when simulation runs") {
        log_capture logs = {};
        audio_fixture fixture = {};
        audio::audio_engine &engine = *fixture.app.context().audio;
        ecs::world &world = *fixture.app.context().world;
        const auto oneShot = [](audio::audio_source &source) {
            source.oneShot = true;
        };
        const ecs::entity quiet = fixture.add_source("quiet", oneShot);
        fixture.source(quiet).volume = 0.1f;   // lowest gain breaks the priority tie, independent of ECS order
        for (u32 index = 1; index < audio::MAX_VOICES; ++index) {
            CAPTURE(index);
            static_cast<void>(fixture.add_source("other", oneShot));
        }
        CONJURE_REQUIRE_OK(fixture.app.step_frame());
        CHECK(fixture.subsystem->stats().voicesStarted == audio::MAX_VOICES);
        const audio::voice_id stolen = fixture.source(quiet).handle.voice;
        CHECK(engine.is_playing(stolen));

        const ecs::entity extra = fixture.add_source("extra", oneShot);
        CONJURE_REQUIRE_OK(fixture.app.step_frame());
        CHECK_FALSE(engine.is_playing(stolen));
        CHECK(engine.is_playing(fixture.source(extra).handle.voice));

        // The mixer acknowledges the steal next frame. Sync clears the handle before the finished list
        // can identify its owner. The other clips are still playing throughout these checks.
        SUBCASE("only the stolen one-shot goes") {
            CONJURE_REQUIRE_OK(fixture.app.step_frame());
            CHECK_FALSE(world.is_alive(quiet));
            CHECK(fixture.subsystem->stats().oneShotsFinished == 1);
            CHECK(fixture.subsystem->owned_voice_count() == audio::MAX_VOICES);
        }
        SUBCASE("a play request waiting when the voice is lost survives until starts are released") {
            fixture.app.context().audioStartsHeld = true;
            fixture.source(quiet).playbackRequest = audio::audio_playback_request::PLAY;
            CONJURE_REQUIRE_OK(fixture.app.step_frame());
            REQUIRE(world.is_alive(quiet));
            CHECK(fixture.source(quiet).playbackRequest == audio::audio_playback_request::PLAY);
            CHECK_FALSE(fixture.source(quiet).handle.voice.is_valid());
            fixture.app.context().audioStartsHeld = false;
            CONJURE_REQUIRE_OK(fixture.app.step_frame());
            REQUIRE(world.is_alive(quiet));
            CHECK(engine.is_playing(fixture.source(quiet).handle.voice));
        }
        SUBCASE("the lost voice is noticed while paused") {
            fixture.app.set_simulation_mode(simulation_mode::PAUSED);
            CONJURE_REQUIRE_OK(fixture.app.step_frame());
            REQUIRE(world.is_alive(quiet));
            CHECK_FALSE(fixture.source(quiet).handle.voice.is_valid());
            CONJURE_REQUIRE_OK(fixture.app.step_frame());   // even the published finished list has moved on
            REQUIRE(world.is_alive(quiet));
            fixture.app.set_simulation_mode(simulation_mode::RUNNING);

            // The voice is already gone. Only its pending retirement and the consumed playOnStart remain.
            const auto checkInterrupted = [&] {
                fixture.step();
                REQUIRE(world.is_alive(quiet));
                CHECK(fixture.source(quiet).handle == audio::source_handle{});
                CHECK_FALSE(fixture.source(quiet).isPlaying);
                CHECK(fixture.subsystem->stats().oneShotsFinished == 0);
            };
            const auto checkRestart = [&] {
                fixture.step();
                REQUIRE(world.is_alive(quiet));
                const audio::voice_id restarted = fixture.source(quiet).handle.voice;
                CHECK(restarted != stolen);
                CHECK(engine.is_playing(restarted));
                CHECK(fixture.source(quiet).isPlaying);
            };
            SUBCASE("switching off the source cancels retirement before the first running sync") {
                REQUIRE(fixture.source(quiet).handle.started_once());
                fixture.enable<audio::audio_source>(quiet, false);
                CHECK(fixture.source(quiet).handle == audio::source_handle{});
                checkInterrupted();
                fixture.enable<audio::audio_source>(quiet, true);
                checkRestart();
            }
            SUBCASE("switching off the object cancels retirement at the first running sync") {
                REQUIRE(fixture.source(quiet).handle.started_once());
                scene::scene &active = fixture.app.context().scenes->active();
                CONJURE_REQUIRE_OK(active.set_enabled(quiet, false));
                checkInterrupted();
                CONJURE_REQUIRE_OK(active.set_enabled(quiet, true));
                checkRestart();
            }
            SUBCASE("switching off only the listener still retires the stolen one-shot") {
                const ecs::entity listener = fixture.add_listener("ear");
                fixture.enable<audio::audio_listener>(listener, false);
                fixture.step();
                CHECK_FALSE(fixture.subsystem->stats().listenerSeen);
                CHECK(engine.listener().gain == 0.0f);
                CHECK_FALSE(world.is_alive(quiet));
                CHECK(fixture.subsystem->stats().oneShotsFinished == 1);
                CHECK(engine.is_playing(fixture.source(extra).handle.voice));
            }
            SUBCASE("the first running frame removes the one-shot") {
                CONJURE_REQUIRE_OK(fixture.app.step_frame());
                CHECK_FALSE(world.is_alive(quiet));
                CHECK(fixture.subsystem->stats().oneShotsFinished == 1);
            }
            SUBCASE("the source is no longer a one-shot") {
                fixture.source(quiet).oneShot = false;
                CONJURE_REQUIRE_OK(fixture.app.step_frame());
                CHECK(world.is_alive(quiet));
                CHECK(fixture.subsystem->stats().oneShotsFinished == 0);
            }
            SUBCASE("the entity was destroyed in the meantime") {
                CONJURE_REQUIRE_OK(world.destroy_entity(quiet));
                CONJURE_REQUIRE_OK(fixture.app.step_frame());
                CHECK(fixture.subsystem->stats().oneShotsFinished == 0);
            }
            SUBCASE("a replacement on the same entity keeps its own lifetime") {
                const audio::audio_source replacement = fixture.source(quiet);
                CONJURE_REQUIRE_OK(world.remove<audio::audio_source>(quiet));
                CONJURE_REQUIRE_OK(world.add<audio::audio_source>(quiet, replacement));
                CONJURE_REQUIRE_OK(fixture.app.step_frame());
                CHECK(world.is_alive(quiet));
                CHECK(fixture.subsystem->stats().oneShotsFinished == 0);
            }
            SUBCASE("a play request arrived after sync dropped the voice") {
                fixture.app.context().audioStartsHeld = true;
                fixture.source(quiet).playbackRequest = audio::audio_playback_request::PLAY;
                CONJURE_REQUIRE_OK(fixture.app.step_frame());
                REQUIRE(world.is_alive(quiet));
                CHECK(fixture.source(quiet).playbackRequest == audio::audio_playback_request::PLAY);
                CHECK(fixture.subsystem->stats().oneShotsFinished == 0);
            }
            SUBCASE("the source plays again before cleanup") {
                fixture.source(quiet).playbackRequest = audio::audio_playback_request::PLAY;
                CONJURE_REQUIRE_OK(fixture.app.step_frame());
                REQUIRE(world.is_alive(quiet));
                CHECK(engine.is_playing(fixture.source(quiet).handle.voice));
                CHECK(fixture.subsystem->stats().oneShotsFinished == 0);
            }
        }
        CHECK_FALSE(engine.is_valid(stolen));
        CHECK(world.is_alive(extra));
    }

    TEST_CASE("audio_subsystem - FadeTo follows manual Play through loading and a paused wait") {
        using request = audio::audio_playback_request;
        assets::asset_slot loading = {};
        audio_fixture fixture = {};
        auto &engine = *fixture.app.context().audio;
        loading.id = fixture.clipId;
        loading.state = assets::asset_state::QUEUED;
        const auto speaker = fixture.add_source("bell", [&](audio::audio_source &source) {
            source.playOnStart = false;
            source.loop = true;
            source.clip = assets::asset_ref<audio::audio_clip>(fixture.clipId, &loading);
            source.playbackRequest = request::PLAY;
        });

        bool paused = false;
        SUBCASE("Play then FadeTo before the first sync") {
            engine.fade_source(speaker.to_u64(), fixture.source(speaker), 0.25f, 0.2f);
        }
        SUBCASE("FadeTo after the request was consumed and the clip arrives during Pause") {
            paused = true;
        }
        fixture.step();
        REQUIRE(fixture.subsystem->stats().requestsHandled == 1);
        REQUIRE(fixture.source(speaker).playbackRequest == request::NONE);
        loading.state = assets::asset_state::LOADING;
        if (paused) {
            engine.fade_source(speaker.to_u64(), fixture.source(speaker), 0.25f, 0.2f);
            fixture.source(speaker).playbackRequest = request::PAUSE;
        }
        fixture.step(18);   // Longer than the fade. No frames of this voice have played.
        loading.state = assets::asset_state::FINALISING;
        fixture.step();
        CHECK(fixture.subsystem->stats().requestsHandled == 0);
        CHECK_FALSE(fixture.source(speaker).handle.voice.is_valid());
        CHECK(fixture.source(speaker).volume == 1.0f);

        fixture.source(speaker).clip = fixture.clip.ref<audio::audio_clip>();
        if (paused) {
            fixture.step(18);
            CHECK_FALSE(fixture.source(speaker).handle.voice.is_valid());
            CHECK(fixture.source(speaker).volume == 1.0f);
            fixture.source(speaker).playbackRequest = request::RESUME;
        }
        fixture.step();
        REQUIRE(fixture.subsystem->stats().voicesStarted == 1);
        const auto voice = fixture.source(speaker).handle.voice;
        REQUIRE(engine.is_playing(voice));
        CHECK(fixture.source(speaker).volume == 1.0f);
        fixture.step(6);
        CHECK(fixture.source(speaker).volume > 0.25f);
        CHECK(fixture.source(speaker).volume < 1.0f);
        fixture.step(12);
        CHECK(fixture.source(speaker).handle.voice == voice);
        CHECK(fixture.source(speaker).volume == 0.25f);
        REQUIRE(engine.voice(voice).has_value());
        CHECK(engine.voice(voice)->volume == 0.25f);
    }

    TEST_CASE("audio_subsystem - cancelling a waiting Play or editing its volume ends its fade") {
        using request = audio::audio_playback_request;
        log_capture logs = {};
        assets::asset_slot loading = {};
        audio_fixture fixture = {};
        loading.id = fixture.clipId;
        loading.state = assets::asset_state::LOADING;
        const auto speaker = fixture.add_source("bell", [&](audio::audio_source &source) {
            source.playOnStart = false;
            source.loop = true;
            source.clip = assets::asset_ref<audio::audio_clip>(fixture.clipId, &loading);
            source.playbackRequest = request::PLAY;
        });
        fixture.app.context().audio->fade_source(speaker.to_u64(), fixture.source(speaker), 0.25f, 0.1f);
        fixture.step();
        REQUIRE_FALSE(fixture.source(speaker).handle.voice.is_valid());

        bool cancelled = true;
        SUBCASE("Stop before arrival") {
            fixture.source(speaker).playbackRequest = request::STOP;
        }
        SUBCASE("a different clip") {
            loading.id = core::uuid(14, 3);
            fixture.source(speaker).clip = assets::asset_ref<audio::audio_clip>(loading.id, &loading);
        }
        SUBCASE("a failed clip") {
            loading.state = assets::asset_state::FAILED;
        }
        SUBCASE("the source goes away and comes back") {
            auto &world = *fixture.app.context().world;
            CONJURE_REQUIRE_OK(world.remove<audio::audio_source>(speaker));
            CONJURE_REQUIRE_OK(world.add<audio::audio_source>(speaker));
            fixture.source(speaker).playOnStart = false;
            fixture.source(speaker).loop = true;
            fixture.source(speaker).clip = assets::asset_ref<audio::audio_clip>(fixture.clipId, &loading);
        }
        SUBCASE("an edit cancels only the fade even if the volume is changed back") {
            fixture.source(speaker).volume = 0.5f;
            cancelled = false;
        }
        fixture.step();
        fixture.source(speaker).volume = 1.0f;
        fixture.source(speaker).clip = fixture.clip.ref<audio::audio_clip>();
        fixture.step();
        CHECK(fixture.source(speaker).isPlaying == !cancelled);
        if (cancelled) {
            fixture.source(speaker).playbackRequest = request::PLAY;
            fixture.step();
        }
        REQUIRE(fixture.source(speaker).isPlaying);
        fixture.step(12);
        CHECK(fixture.source(speaker).volume == 1.0f);
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("audio_subsystem - a failed manual Play with a fade reports the missing clip only once") {
        audio_fixture fixture = {};
        log_capture logs = {};
        logs.allow_errors();
        auto &manager = *fixture.app.context().assets;
        const auto missing = core::uuid(14, 4);
        const auto speaker = fixture.add_source("missing", [&](audio::audio_source &source) {
            source.playOnStart = false;
            source.clip = manager.bind<audio::audio_clip>(missing);
            source.playbackRequest = audio::audio_playback_request::PLAY;
        });
        const auto handle = manager.load(missing);
        fixture.app.context().audio->fade_source(speaker.to_u64(), fixture.source(speaker), 0.25f, 0.1f);
        fixture.step(12);
        REQUIRE(handle.state() == assets::asset_state::FAILED);
        fixture.step(12);
        CHECK(logs.contains(core::log_level::ERR, "failed to load"));
        CHECK(count_warnings(logs, "failed to load") == 0);
        CHECK(logs.count(core::log_level::ERR) == 1);
        CHECK_FALSE(fixture.source(speaker).isPlaying);
        CHECK(fixture.source(speaker).volume == 1.0f);
        CHECK(fixture.subsystem->stats().requestsHandled == 0);
    }

    TEST_CASE("audio_subsystem - a fade waits for the first play on start voice") {
        audio_fixture fixture = {};
        auto &assets = *fixture.app.context().assets;
        auto &engine = *fixture.app.context().audio;
        fixture.clip.reset();
        (void)assets.collect();
        const auto speaker = fixture.add_source("music", [](audio::audio_source &source) {
            source.loop = true;
        });
        engine.fade_source(speaker.to_u64(), fixture.source(speaker), 0.25f, 0.10f);
        fixture.step(4);
        CHECK_FALSE(fixture.source(speaker).isPlaying);
        CHECK(fixture.source(speaker).volume == 1.0f);
        const auto loaded = assets.load_blocking(fixture.clipId);
        CONJURE_REQUIRE_OK(loaded);
        fixture.source(speaker).clip = assets.bind<audio::audio_clip>(fixture.clipId);
        fixture.step(16);
        CHECK(fixture.source(speaker).isPlaying);
        CHECK(fixture.source(speaker).volume == 0.25f);
    }

    TEST_CASE("audio_subsystem - a fade requested before sync follows the copy and leaves the original alone") {
        audio_fixture fixture = {};
        auto &engine = *fixture.app.context().audio;
        const auto original = fixture.add_source("original", [](audio::audio_source &source) {
            source.loop = true;
        });
        fixture.step(12);
        const auto voice = fixture.source(original).handle.voice;
        REQUIRE(engine.is_playing(voice));
        const auto bytes = fixture.source(original);
        const auto copy = fixture.add_source("copy", [&](audio::audio_source &source) { source = bytes; });
        engine.fade_source(copy.to_u64(), fixture.source(copy), 0.0f, 0.1f);
        fixture.step(12);
        CHECK(fixture.source(copy).handle.voice != voice);
        CHECK(fixture.source(copy).volume == 0.0f);
        CHECK(fixture.source(original).volume == 1.0f);
        CHECK(engine.is_playing(voice));
    }

    TEST_CASE("audio_subsystem - Play then FadeTo on a manual copy starts its own crossfade") {
        audio_fixture fixture = {};
        auto &engine = *fixture.app.context().audio;
        const auto original = fixture.add_source("original", [](audio::audio_source &source) {
            source.loop = true;
            source.playOnStart = false;
            source.playbackRequest = audio::audio_playback_request::PLAY;
        });
        fixture.step(12);
        const auto bytes = fixture.source(original);
        REQUIRE(engine.is_playing(bytes.handle.voice));
        const auto copy = fixture.add_source("copy", [&](audio::audio_source &source) {
            source = bytes;
            source.volume = 0.0f;
            source.playbackRequest = audio::audio_playback_request::PLAY;
        });
        engine.fade_source(copy.to_u64(), fixture.source(copy), 1.0f, 2.0f);
        fixture.step(60);
        const auto &synced = fixture.source(copy);
        REQUIRE(synced.handle.voice != bytes.handle.voice);
        CHECK(engine.is_playing(synced.handle.voice));
        CHECK(synced.volume == doctest::Approx(0.5f).epsilon(0.06));
        fixture.step(65);
        CHECK(fixture.source(copy).volume == 1.0f);
        CHECK(fixture.source(original).volume == 1.0f);
        CHECK(engine.is_playing(bytes.handle.voice));
    }

    TEST_CASE("audio_subsystem - a copied source gets its own voice and never touches the original's") {
        log_capture logs = {};
        audio_fixture fixture = {};
        audio::audio_engine &engine = *fixture.app.context().audio;
        ecs::world &world = *fixture.app.context().world;
        const ecs::entity original = fixture.add_source("original", [](audio::audio_source &source) {
            source.loop = true;
        });
        CONJURE_REQUIRE_OK(fixture.app.step_frame());
        const audio::voice_id originalVoice = fixture.source(original).handle.voice;
        REQUIRE(engine.is_playing(originalVoice));

        // What entity.duplicate, a prefab made from a playing source and a restored snapshot all produce: the
        // component bytes, voice handle included, on another entity.
        const core::result<ecs::entity> copy = fixture.app.context().scenes->active().create_entity(
          core::string_id("copy")
        );
        CONJURE_REQUIRE_OK(copy);
        CONJURE_REQUIRE_OK(world.add<audio::audio_source>(copy.value(), fixture.source(original)));
        REQUIRE(fixture.source(copy.value()).handle.voice == originalVoice);

        CONJURE_REQUIRE_OK(fixture.app.step_frame());
        const audio::voice_id copyVoice = fixture.source(copy.value()).handle.voice;
        CHECK(copyVoice != originalVoice);
        CHECK(engine.is_playing(copyVoice));
        CHECK(fixture.source(original).handle.voice == originalVoice);
        CHECK(engine.is_playing(originalVoice));
        CHECK(fixture.subsystem->owned_voice_count() == 2);

        // Destroying the copy gives back the copy's voice only.
        CONJURE_REQUIRE_OK(world.destroy_entity(copy.value()));
        for (u32 frame = 0; frame < 8; ++frame) {
            CONJURE_REQUIRE_OK(fixture.app.step_frame());
        }
        CHECK_FALSE(engine.is_valid(copyVoice));
        CHECK(engine.is_playing(originalVoice));
        CHECK(fixture.subsystem->owned_voice_count() == 1);
    }

    TEST_CASE("audio_subsystem - sources and listeners can be switched off") {
        engine_config config = engine_test::inline_config();
        config.audio.enabled = false;
        application app(engine_test::make_desc(config));
        CONJURE_REQUIRE_OK(app.initialise());
        const ecs::component_registry &registry = *app.context().components;
        CHECK(registry.info(registry.id_of<audio::audio_source>()).is_switchable());
        CHECK(registry.info(registry.id_of<audio::audio_listener>()).is_switchable());
        app.shutdown();
    }

    TEST_CASE("audio_subsystem - a source that is switched off is silent and starts over when it is on again") {
        audio_fixture fixture = {};
        audio::audio_engine &engine = *fixture.app.context().audio;

        SUBCASE("play on start: from the beginning") {
            const ecs::entity music = fixture.add_source("music", [](audio::audio_source &source) {
                source.loop = true;
            });
            fixture.step(4);
            const audio::voice_id before = fixture.source(music).handle.voice;
            REQUIRE(engine.is_playing(before));
            REQUIRE(engine.voice(before)->cursorFrames > 0);

            // The voice goes at once, not at the next frame, and the component keeps no trace of it.
            fixture.enable<audio::audio_source>(music, false);
            CHECK(fixture.subsystem->owned_voice_count() == 0);
            CHECK_FALSE(fixture.source(music).isPlaying);
            CHECK_FALSE(fixture.heard());
            CHECK(fixture.source(music).handle == audio::source_handle{});
            fixture.step(8);
            CHECK_FALSE(engine.is_valid(before));

            fixture.enable<audio::audio_source>(music, true);
            fixture.step();
            const audio::voice_id after = fixture.source(music).handle.voice;
            CHECK(fixture.source(music).isPlaying);
            REQUIRE(engine.is_playing(after));
            CHECK(after != before);
            CHECK(engine.voice(after)->cursorFrames == 0);
            CHECK(fixture.heard());
        }
        SUBCASE("without play on start: silent until it is played") {
            const ecs::entity radio = fixture.add_source("radio", [](audio::audio_source &source) {
                source.loop = true;
                source.playOnStart = false;
                source.playbackRequest = audio::audio_playback_request::PLAY;
            });
            fixture.step();
            REQUIRE(fixture.source(radio).isPlaying);
            fixture.enable<audio::audio_source>(radio, false);
            fixture.step();
            fixture.enable<audio::audio_source>(radio, true);
            CHECK_FALSE(fixture.heard());
            CHECK(fixture.subsystem->owned_voice_count() == 0);
            fixture.source(radio).playbackRequest = audio::audio_playback_request::PLAY;
            CHECK(fixture.heard());
            CHECK(fixture.source(radio).isPlaying);
        }
        SUBCASE("a sound that had ended starts again too") {
            const ecs::entity beep = fixture.add_source("beep", [](audio::audio_source &) {});
            fixture.step(30);
            REQUIRE_FALSE(fixture.source(beep).isPlaying);
            REQUIRE(fixture.source(beep).handle.started_once());
            fixture.enable<audio::audio_source>(beep, false);
            SUBCASE("a frame later") {
                fixture.step();
            }
            SUBCASE("in the same frame") {}
            fixture.enable<audio::audio_source>(beep, true);
            fixture.step();
            CHECK(fixture.subsystem->stats().voicesStarted == 1);
            CHECK(fixture.source(beep).isPlaying);
        }
        SUBCASE("off from the start: it plays once it is switched on") {
            const ecs::entity late = fixture.add_source("late", [](audio::audio_source &source) {
                source.loop = true;
            });
            fixture.enable<audio::audio_source>(late, false);
            fixture.step(3);
            CHECK(engine.active_voice_count() == 0);
            fixture.enable<audio::audio_source>(late, true);
            CHECK(fixture.heard());
        }
        SUBCASE("a copy of a playing source that is off lets the original play on") {
            const ecs::entity original = fixture.add_source("original", [](audio::audio_source &source) {
                source.loop = true;
            });
            fixture.step();
            const audio::voice_id voice = fixture.source(original).handle.voice;
            const audio::audio_source bytes = fixture.source(original);
            const ecs::entity copy = fixture.add_source("copy", [&bytes](audio::audio_source &source) {
                source = bytes;
            });
            fixture.enable<audio::audio_source>(copy, false);
            fixture.step(3);
            CHECK(engine.is_playing(voice));
            CHECK(fixture.subsystem->owned_voice_count() == 1);
        }
    }

    TEST_CASE("audio_subsystem - off and on in one frame starts a sound again, in one command buffer it plays on") {
        audio_fixture fixture = {};
        audio::audio_engine &engine = *fixture.app.context().audio;
        ecs::world &world = *fixture.app.context().world;
        const ecs::entity music = fixture.add_source("music", [](audio::audio_source &source) {
            source.loop = true;
        });
        fixture.step(3);
        const audio::voice_id before = fixture.source(music).handle.voice;
        REQUIRE(engine.is_playing(before));
        const ecs::component_id sourceId = world.registry().id_of<audio::audio_source>();
        SUBCASE("called directly") {
            fixture.enable<audio::audio_source>(music, false);
            fixture.enable<audio::audio_source>(music, true);
            fixture.step();
            CHECK(fixture.source(music).handle.voice != before);
            CHECK(fixture.source(music).isPlaying);
        }
        SUBCASE("recorded together") {
            ecs::command_buffer commands(world);
            commands.set_component_enabled(music, sourceId, false);
            commands.set_component_enabled(music, sourceId, true);
            CHECK(world.flush(commands).skipped == 0);
            fixture.step();
            CHECK(fixture.source(music).handle.voice == before);
            CHECK(engine.is_playing(before));
        }
        CHECK(fixture.subsystem->owned_voice_count() == 1);
    }

    TEST_CASE("audio_subsystem - a one-shot source that is switched off has not finished") {
        audio_fixture fixture = {};
        ecs::world &world = *fixture.app.context().world;
        const ecs::entity once = fixture.add_source("once", [](audio::audio_source &source) {
            source.oneShot = true;
        });
        fixture.step();
        REQUIRE(fixture.source(once).isPlaying);
        fixture.enable<audio::audio_source>(once, false);
        fixture.step(30);
        REQUIRE(world.is_alive(once));
        // On again it plays from the beginning, to its end this time.
        fixture.enable<audio::audio_source>(once, true);
        fixture.step();
        REQUIRE(world.is_alive(once));
        CHECK(fixture.source(once).isPlaying);
        fixture.step(30);
        CHECK_FALSE(world.is_alive(once));
    }

    TEST_CASE("audio_subsystem - play on a source that is off does nothing but say so") {
        log_capture logs = {};
        audio_fixture fixture = {};
        ecs::world &world = *fixture.app.context().world;
        const ecs::entity radio = fixture.add_source("radio", [](audio::audio_source &source) {
            source.loop = true;
            source.playOnStart = false;
        });
        fixture.enable<audio::audio_source>(radio, false);
        constexpr std::string_view DROPPED = "'radio' is asked to play, but its audio_source is switched off";

        SUBCASE("the request is dropped with one WARN and doesn't wait for the switch") {
            fixture.source(radio).playbackRequest = audio::audio_playback_request::PLAY;
            fixture.step(3);
            CHECK(fixture.source(radio).playbackRequest == audio::audio_playback_request::NONE);
            CHECK(count_warnings(logs, DROPPED) == 1);
            CHECK(fixture.app.context().audio->active_voice_count() == 0);
            fixture.enable<audio::audio_source>(radio, true);
            CHECK_FALSE(fixture.heard());
        }
        SUBCASE("the other requests are dropped without a word") {
            fixture.source(radio).playbackRequest = audio::audio_playback_request::STOP;
            fixture.step();
            CHECK(fixture.source(radio).playbackRequest == audio::audio_playback_request::NONE);
            CHECK(logs.count(core::log_level::WARN) == 0);
        }
        SUBCASE("switched on and played") {
            fixture.enable<audio::audio_source>(radio, true);
            fixture.source(radio).playbackRequest = audio::audio_playback_request::PLAY;
            CHECK(fixture.heard());
            CHECK(count_warnings(logs, DROPPED) == 0);
        }
        SUBCASE("switched on in a command buffer and played before it is applied") {
            ecs::command_buffer commands(world);
            commands.set_component_enabled(radio, world.registry().id_of<audio::audio_source>(), true);
            fixture.source(radio).playbackRequest = audio::audio_playback_request::PLAY;
            CHECK(world.flush(commands).skipped == 0);
            CHECK(fixture.heard());
            CHECK(count_warnings(logs, DROPPED) == 0);
        }
    }

    TEST_CASE("audio_subsystem - play on a source that is off is told once until the source is on again") {
        log_capture logs = {};
        audio_fixture fixture = {};
        const auto add_silent = [&fixture](std::string_view name) {
            const ecs::entity added = fixture.add_source(name, [](audio::audio_source &source) {
                source.playOnStart = false;
            });
            fixture.enable<audio::audio_source>(added, false);
            return added;
        };
        const auto ask = [&fixture](ecs::entity target, u32 frames) {
            for (u32 frame = 0; frame < frames; ++frame) {
                fixture.source(target).playbackRequest = audio::audio_playback_request::PLAY;
                fixture.step();
            }
        };
        constexpr std::string_view RADIO = "'radio' is asked to play";
        constexpr std::string_view SIREN = "'siren' is asked to play";
        const ecs::entity radio = add_silent("radio");
        const ecs::entity siren = add_silent("siren");
        ask(radio, 100);
        CHECK(count_warnings(logs, RADIO) == 1);
        CHECK(count_warnings(logs, "This is said once until it is on again.") == 1);
        ask(siren, 10);
        ask(radio, 10);
        CHECK(count_warnings(logs, RADIO) == 1);
        CHECK(count_warnings(logs, SIREN) == 1);

        SUBCASE("on for some frames in between") {
            fixture.enable<audio::audio_source>(radio, true);
            fixture.step(3);
            fixture.enable<audio::audio_source>(radio, false);
            ask(radio, 10);
            ask(siren, 10);
            CHECK(count_warnings(logs, RADIO) == 2);
            CHECK(count_warnings(logs, SIREN) == 1);
        }
        SUBCASE("on and off between two frames") {
            fixture.enable<audio::audio_source>(radio, true);
            fixture.enable<audio::audio_source>(radio, false);
            ask(radio, 10);
            CHECK(count_warnings(logs, RADIO) == 2);
        }
        SUBCASE("in the next run of the game, which starts with a scene that is loaded again") {
            fixture.app.context().scenes->active().clear();
            ask(add_silent("radio"), 10);
            CHECK(count_warnings(logs, RADIO) == 2);
        }
    }

    TEST_CASE("audio_subsystem - the first listener that is on hears") {
        audio_fixture fixture = {};
        audio::audio_engine &engine = *fixture.app.context().audio;
        const ecs::entity first = fixture.add_listener("first", 0.5f);
        const ecs::entity second = fixture.add_listener("second", 0.25f);
        fixture.step();
        CHECK(engine.listener().gain == 0.5f);
        fixture.enable<audio::audio_listener>(first, false);
        fixture.step();
        CHECK(fixture.subsystem->stats().listenerSeen);
        CHECK(engine.listener().gain == 0.25f);
        fixture.enable<audio::audio_listener>(second, false);
        fixture.enable<audio::audio_listener>(first, true);
        fixture.step();
        CHECK(engine.listener().gain == 0.5f);
    }

    TEST_CASE("audio_subsystem - nothing is heard while there are listeners and none of them is on") {
        log_capture logs = {};
        audio_fixture fixture = {};
        audio::audio_engine &engine = *fixture.app.context().audio;
        ecs::world &world = *fixture.app.context().world;
        const ecs::entity ears = fixture.add_listener("ears", 0.5f);
        const ecs::entity spare = fixture.add_listener("spare", 0.25f);
        CONJURE_UNUSED(fixture.add_source("music", [](audio::audio_source &source) {
            source.loop = true;
        }));
        fixture.play_directly();
        fixture.enable<audio::audio_listener>(spare, false);
        REQUIRE(fixture.heard());
        REQUIRE(count_warnings(logs, SILENCE) == 0);

        fixture.enable<audio::audio_listener>(ears, false);
        CHECK_FALSE(fixture.heard());
        CHECK_FALSE(fixture.subsystem->stats().listenerSeen);
        // The sounds play on unheard, and one that starts now is no louder.
        CHECK(engine.active_voice_count() == 2);
        CONJURE_UNUSED(fixture.add_source("later", [](audio::audio_source &source) {
            source.loop = true;
        }));
        CHECK_FALSE(fixture.heard());
        CHECK(count_warnings(logs, SILENCE) == 1);

        // Whatever ends it leaves no silence behind.
        SUBCASE("one is switched on") {
            fixture.enable<audio::audio_listener>(spare, true);
            CHECK(fixture.heard());
            CHECK(engine.listener().gain == 0.25f);
        }
        SUBCASE("the listeners are destroyed: heard as before the silence") {
            CONJURE_REQUIRE_OK(world.destroy_entity(ears));
            CHECK_FALSE(fixture.heard());
            CONJURE_REQUIRE_OK(world.remove<audio::audio_listener>(spare));
            CHECK(fixture.heard());
            CHECK(engine.listener().gain == 0.5f);
        }
        SUBCASE("the world is cleared, as a scene that is loaded or restored does") {
            world.clear();
            CHECK(fixture.heard());
            CHECK(engine.listener().gain == 0.5f);
        }
        engine.stop_all();
        fixture.step(3);
    }

    TEST_CASE("audio_subsystem - old scenes and prefabs migrate Active to the listener switch without changing gain") {
        audio_fixture fixture = {};
        const auto &registry = fixture.app.context().world->registry();
        for (const bool prefab : {true, false}) {
            for (const bool enabled : {false, true}) {
                CAPTURE(prefab);
                CAPTURE(enabled);
                const auto listener = core::json::object({{"gain", 0.5f}, {"active", enabled}});
                const auto components = core::json::object({
                  {"conjure.audio.audio_listener", listener},
                  {"conjure.scene.guid", core::json::object({{"value", "22222222-0000-4000-8000-000000000001"}})},
                });
                const auto entities = core::json::array({core::json::object({{"components", components}})});
                const auto old = core::json::object({
                  {"format", prefab ? "conjure.prefab" : "conjure.scene"}, {"version", 1}, {"name", "Ears"},
                  {"archive", core::json::object({{"entities", entities}})},
                });
                core::json::writer out = {};
                if (prefab) {
                    const auto read = scene::scene_serializer::parse_prefab(old.root(), registry);
                    CONJURE_REQUIRE_OK(read);
                    CONJURE_REQUIRE_OK(scene::scene_serializer::write_prefab(read.value(), out));
                } else {
                    const auto read = scene::scene_serializer::parse_document(old.root(), registry);
                    CONJURE_REQUIRE_OK(read);
                    CONJURE_REQUIRE_OK(scene::scene_serializer::write_document(read.value(), out));
                }
                const auto saved = core::json::document::parse(out.finish());
                CONJURE_REQUIRE_OK(saved);
                const auto values = saved.value().root()["archive"]["entities"][0]["components"];
                const auto ears = values["conjure.audio.audio_listener"];
                CHECK_FALSE(ears.contains("active"));
                CHECK(ears["gain"].as_f32() == 0.5f);
                CHECK(values.contains("conjure.audio.audio_listener:off") == !enabled);
                CHECK(saved.value().root()["version"].as_i64() == 1);
            }
        }
    }

    TEST_CASE("audio_subsystem - switching the last listener off silences the scene until it returns") {
        log_capture logs = {};
        audio_fixture fixture = {};
        const ecs::entity ears = fixture.add_listener("ears");
        CONJURE_UNUSED(fixture.add_source("music", [](audio::audio_source &source) {
            source.loop = true;
        }));
        REQUIRE(fixture.heard());
        auto &world = *fixture.app.context().world;
        const auto id = world.registry().id_of<audio::audio_listener>();
        REQUIRE(world.has_raw(ears, id));
        CONJURE_REQUIRE_OK(world.set_component_enabled(ears, id, false));
        CHECK_FALSE(fixture.heard());
        CHECK(count_warnings(logs, SILENCE) == 1);
        CONJURE_REQUIRE_OK(world.set_component_enabled(ears, id, true));
        CHECK(fixture.heard());
    }

    TEST_CASE("audio_subsystem - the silence is told once in every run of the game, never while editing") {
        // The editor's states: it holds the starts back unless the game runs, and pauses the engine with the game.
        log_capture logs = {};
        audio_fixture fixture = {};
        engine_context &context = fixture.app.context();
        const ecs::entity ears = fixture.add_listener("ears");
        context.audioStartsHeld = true;
        fixture.enable<audio::audio_listener>(ears, false);
        fixture.step(3);
        CHECK(count_warnings(logs, SILENCE) == 0);
        // Play.
        context.audioStartsHeld = false;
        fixture.step(3);
        CHECK(count_warnings(logs, SILENCE) == 1);
        // Pause and resume.
        context.audioStartsHeld = true;
        context.audio->set_paused(true);
        fixture.step(3);
        context.audioStartsHeld = false;
        context.audio->set_paused(false);
        fixture.step(3);
        CHECK(count_warnings(logs, SILENCE) == 1);
        // Stop, and play again.
        context.audioStartsHeld = true;
        fixture.step(3);
        context.audioStartsHeld = false;
        fixture.step(3);
        CHECK(count_warnings(logs, SILENCE) == 2);
    }

    TEST_CASE("regression - #428 a source on an entity that is switched off is silent") {
        // Only the entity's mesh and scripts went with it: its sound played on, and one with play on start began.
        log_capture logs = {};
        audio_fixture fixture = {};
        scene::scene &active = fixture.app.context().scenes->active();
        audio::audio_engine &engine = *fixture.app.context().audio;
        const core::result<ecs::entity> parent = active.create_entity(core::string_id("parent"));
        CONJURE_REQUIRE_OK(parent);
        const ecs::entity music = fixture.add_source("music", [](audio::audio_source &source) {
            source.loop = true;
        });
        CONJURE_REQUIRE_OK(active.set_parent(music, parent.value()));
        ecs::entity switched = music;
        SUBCASE("disabled itself") {
            switched = music;
        }
        SUBCASE("under a disabled parent") {
            switched = parent.value();
        }
        REQUIRE(fixture.heard());
        const audio::voice_id before = fixture.source(music).handle.voice;

        CONJURE_REQUIRE_OK(active.set_enabled(switched, false));
        CHECK_FALSE(fixture.heard());
        CHECK(fixture.subsystem->owned_voice_count() == 0);
        CHECK_FALSE(fixture.source(music).isPlaying);
        fixture.source(music).playbackRequest = audio::audio_playback_request::PLAY;
        CHECK_FALSE(fixture.heard());
        CHECK(count_warnings(logs, "'music' is asked to play, but its entity or a parent of it is switched off") == 1);

        // On again it starts over, as a component that is switched on does.
        CONJURE_REQUIRE_OK(active.set_enabled(switched, true));
        fixture.step();
        const audio::voice_id after = fixture.source(music).handle.voice;
        CHECK(after != before);
        REQUIRE(engine.is_playing(after));
        CHECK(engine.voice(after)->cursorFrames == 0);
        CHECK(fixture.heard());

        // Off and on before a sync sees it, the sound plays on.
        CONJURE_REQUIRE_OK(active.set_enabled(switched, false));
        CONJURE_REQUIRE_OK(active.set_enabled(switched, true));
        fixture.step();
        CHECK(fixture.source(music).handle.voice == after);
        CHECK(engine.is_playing(after));
    }

    TEST_CASE("regression - #428 play on a source whose entity is off is told once until the entity is on again") {
        log_capture logs = {};
        audio_fixture fixture = {};
        scene::scene &active = fixture.app.context().scenes->active();
        const core::result<ecs::entity> parent = active.create_entity(core::string_id("parent"));
        CONJURE_REQUIRE_OK(parent);
        const ecs::entity radio = fixture.add_source("radio", [](audio::audio_source &source) {
            source.playOnStart = false;
        });
        CONJURE_REQUIRE_OK(active.set_parent(radio, parent.value()));
        const auto ask = [&fixture, radio](u32 frames) {
            for (u32 frame = 0; frame < frames; ++frame) {
                fixture.source(radio).playbackRequest = audio::audio_playback_request::PLAY;
                fixture.step();
            }
        };
        constexpr std::string_view ENTITY =
          "'radio' is asked to play, but its entity or a parent of it is switched off";
        constexpr std::string_view SOURCE = "'radio' is asked to play, but its audio_source is switched off";
        CONJURE_REQUIRE_OK(active.set_enabled(parent.value(), false));
        ask(100);
        CHECK(count_warnings(logs, ENTITY) == 1);
        // It is still off, by its own switch and later by its component's: only the second is news.
        CONJURE_REQUIRE_OK(active.set_enabled(radio, false));
        CONJURE_REQUIRE_OK(active.set_enabled(parent.value(), true));
        ask(10);
        CHECK(count_warnings(logs, ENTITY) == 1);
        CHECK(count_warnings(logs, SOURCE) == 0);
        fixture.enable<audio::audio_source>(radio, false);
        CONJURE_REQUIRE_OK(active.set_enabled(radio, true));
        ask(10);
        CHECK(count_warnings(logs, ENTITY) == 1);
        CHECK(count_warnings(logs, SOURCE) == 1);
        // The entity was on for those frames, its source was not.
        CONJURE_REQUIRE_OK(active.set_enabled(parent.value(), false));
        ask(10);
        CHECK(count_warnings(logs, ENTITY) == 2);
        CONJURE_REQUIRE_OK(active.set_enabled(parent.value(), true));
        ask(10);
        CHECK(count_warnings(logs, SOURCE) == 1);
    }

    TEST_CASE("regression - #428 a sound comes back only when its component, its entity and every parent are on") {
        audio_fixture fixture = {};
        scene::scene &active = fixture.app.context().scenes->active();
        const core::result<ecs::entity> parent = active.create_entity(core::string_id("parent"));
        CONJURE_REQUIRE_OK(parent);
        const ecs::entity music = fixture.add_source("music", [](audio::audio_source &source) {
            source.loop = true;
        });
        CONJURE_REQUIRE_OK(active.set_parent(music, parent.value()));
        CONJURE_REQUIRE_OK(active.set_enabled(parent.value(), false));
        CONJURE_REQUIRE_OK(active.set_enabled(music, false));
        fixture.enable<audio::audio_source>(music, false);
        CHECK_FALSE(fixture.heard());
        CONJURE_REQUIRE_OK(active.set_enabled(parent.value(), true));
        CHECK_FALSE(fixture.heard());
        CONJURE_REQUIRE_OK(active.set_enabled(music, true));
        CHECK_FALSE(fixture.heard());
        fixture.enable<audio::audio_source>(music, true);
        CHECK(fixture.heard());
    }

    TEST_CASE("regression - #428 a listener on an entity that is switched off doesn't hear") {
        log_capture logs = {};
        audio_fixture fixture = {};
        scene::scene &active = fixture.app.context().scenes->active();
        audio::audio_engine &engine = *fixture.app.context().audio;
        const core::result<ecs::entity> player = active.create_entity(core::string_id("player"));
        CONJURE_REQUIRE_OK(player);
        const ecs::entity ears = fixture.add_listener("ears", 0.5f);
        CONJURE_REQUIRE_OK(active.set_parent(ears, player.value()));
        // The first listener in the order of the archetypes hears: the ears reach theirs in this frame, and the tag
        // gives the spare one an archetype after it.
        CONJURE_REQUIRE_OK(fixture.app.step_frame());
        const ecs::entity spare = fixture.add_listener("spare", 0.25f);
        CONJURE_REQUIRE_OK(active.set_tag(spare, core::string_id("fallback")));
        CONJURE_UNUSED(fixture.add_source("music", [](audio::audio_source &source) {
            source.loop = true;
        }));
        REQUIRE(fixture.heard());
        CHECK(engine.listener().gain == 0.5f);

        // The player goes, and the next listener hears.
        CONJURE_REQUIRE_OK(active.set_enabled(player.value(), false));
        CHECK(fixture.heard());
        CHECK(engine.listener().gain == 0.25f);
        CHECK(count_warnings(logs, SILENCE) == 0);
        // Without one, nobody does.
        CONJURE_REQUIRE_OK(active.set_enabled(spare, false));
        CHECK_FALSE(fixture.heard());
        CHECK(count_warnings(logs, SILENCE) == 1);
        CONJURE_REQUIRE_OK(active.set_enabled(player.value(), true));
        CHECK(fixture.heard());
        CHECK(engine.listener().gain == 0.5f);
    }
}
