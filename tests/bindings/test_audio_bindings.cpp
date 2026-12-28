#include "conjure/testing/doctest.h"

#include "conjure/testing/approx.h"
#include "conjure/testing/log_capture.h"
#include "conjure/testing/test_environment.h"
#include "bindings_test_support.h"

#include "conjure/assets/asset_manager.h"
#include "conjure/assets/asset_ref.h"
#include "conjure/assets/asset_source.h"
#include "conjure/assets/cooked_blob.h"
#include "conjure/audio/audio_engine.h"
#include "conjure/audio/audio_types.h"
#include "conjure/audio/clip.h"
#include "conjure/audio/clip_asset.h"
#include "conjure/audio/components.h"
#include "conjure/audio/mix_groups.h"
#include "conjure/audio/null_backend.h"
#include "conjure/audio/voice.h"
#include "conjure/bindings/bindings_error.h"
#include "conjure/bindings/marshal.h"
#include "conjure/core/hash.h"
#include "conjure/core/string_id.h"
#include "conjure/engine/application.h"
#include "conjure/scene/scene.h"
#include "conjure/scene/scene_manager.h"
#include "conjure/scripting/native_api.h"
#include "conjure/scripting/null_script_host.h"
#include "conjure/scripting/script_host.h"
#include "conjure/scripting/script_runtime.h"
#include "engine/subsystems/audio_components.h"

#include <algorithm>
#include <limits>
#include <memory>
#include <utility>
#include <vector>

// audio_* (docs/design/15_bindings.md 10, B8, R50): the entity entries write playbackRequest, engine.audio_sync
// turns it into voices (asserted through the headless application), one-shots need a resident clip, group
// and master gains round-trip and clip_duration reads the payload.

using namespace conjure;
using namespace conjure::bindings;
using namespace conjure::testing;
using namespace bindings_test;

namespace {

    struct audio_fixture {
        bare_fixture base;
        assets::asset_id clip = {};

        audio_fixture() :
            base(make_options()) {
            clip = base.publish_clip(3, "assets://audio/tone.wav");
        }

        [[nodiscard]] static bare_fixture_options make_options() noexcept {
            bare_fixture_options options = {};
            options.audio = true;
            return options;
        }

        [[nodiscard]] ecs::entity spawn_source() {
            const ecs::entity entity = base.create("speaker");
            audio::audio_source source = {};
            source.playOnStart = false;
            source.spatial = false;
            source.clip = base.assets.bind<audio::audio_clip>(clip);
            CONJURE_REQUIRE_OK(base.world.add<audio::audio_source>(entity, source));
            return entity;
        }
    };
}

TEST_SUITE("bindings/audio_bindings") {

    TEST_CASE("audio - C# pauses the named group and reads back a fade [dotnet]" * doctest::timeout(120)) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        managed_app fixture = {};
        auto &engine = CONJURE_REQUIRE_NOT_NULL(fixture.app().context().audio);
        audio::group_desc group = {};
        group.name = core::string_id("probe");
        group.parent = audio::MASTER_GROUP;
        const auto made = engine.create_group(group);
        CONJURE_REQUIRE_OK(made);
        const auto speaker = fixture.create("speaker");
        audio::audio_source source = {};
        source.playOnStart = false;
        CONJURE_REQUIRE_OK(fixture.app().context().world->add<audio::audio_source>(speaker, source));
        const auto probe = fixture.attach(speaker, "Conjure.TestScripts.SoundCallsProbe", 3);
        CHECK(fixture.field_f64(probe, "ReadBack") == 0.375);
        const auto info = engine.group(*made);
        REQUIRE(info.has_value());
        CHECK(info->effectivePaused);
        CHECK_FALSE(engine.group(audio::MASTER_GROUP)->effectivePaused);
    }

    TEST_CASE("audio - C# FadeTo keeps the requested duration [dotnet]" * doctest::timeout(120)) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        managed_app fixture = {};
        auto &app = fixture.app();
        const auto speaker = fixture.create("speaker");
        const auto cooked = audio::cook_clip(make_test_wav(), audio::clip_import_settings{});
        CONJURE_REQUIRE_OK(cooked);
        const assets::cooked_blob_header header = {
            .type = assets::asset_type_traits<audio::audio_clip>::id(),
            .typeVersion = 1,
            .importerVersion = 1,
            .id = test_uuid(3)
        };
        auto memory = std::make_unique<assets::memory_asset_source>();
        memory->add(assets::make_cooked_blob(header, {}, cooked.value()), "assets://audio/tone.wav");
        app.context().assets->add_source(std::move(memory));
        const auto loaded = app.context().assets->load_blocking(header.id);
        CONJURE_REQUIRE_OK(loaded);
        const audio::audio_source source = {
            .clip = app.context().assets->bind<audio::audio_clip>(header.id),
            .loop = true,
            .spatial = false,
            .playOnStart = false
        };
        CONJURE_REQUIRE_OK(app.context().world->add<audio::audio_source>(speaker, source));
        const auto probe = fixture.attach(speaker, "Conjure.TestScripts.TimedSoundProbe", 16);
        const f64 midway = fixture.field_f64(probe, "ReadBack");
        CHECK(midway > 0.60);
        CHECK(midway < 0.80);
        fixture.step(20);
        CHECK(fixture.field_f64(probe, "ReadBack") == 0.375);
    }

    TEST_CASE("audio - a looping fade follows playback through pause and can leave silence") {
        auto app = make_app(headless_config());
        CONJURE_REQUIRE_OK(app->initialise());
        auto &api = CONJURE_REQUIRE_NOT_NULL(app->context().scripting).native_api();
        auto &world = *app->context().world;
        const auto speaker = app->context().scenes->active().create_entity(core::string_id("speaker"));
        CONJURE_REQUIRE_OK(speaker);
        const u64 id = speaker.value().to_u64();
        const auto cooked = audio::cook_clip(make_test_wav(), audio::clip_import_settings{});
        CONJURE_REQUIRE_OK(cooked);
        const assets::cooked_blob_header header = {
            .type = assets::asset_type_traits<audio::audio_clip>::id(),
            .typeVersion = 1,
            .importerVersion = 1,
            .id = test_uuid(3)
        };
        auto memory = std::make_unique<assets::memory_asset_source>();
        memory->add(assets::make_cooked_blob(header, {}, cooked.value()), "assets://audio/tone.wav");
        app->context().assets->add_source(std::move(memory));
        {
            const auto loaded = app->context().assets->load_blocking(header.id);
            CONJURE_REQUIRE_OK(loaded);
            const audio::audio_source source = {
                .clip = app->context().assets->bind<audio::audio_clip>(header.id),
                .loop = true,
                .spatial = false,
                .playOnStart = false
            };
            CONJURE_REQUIRE_OK(world.add<audio::audio_source>(speaker.value(), source));
            const auto frames = [&](u32 count) {
                for (u32 i = 0; i < count; ++i) {
                    CONJURE_REQUIRE_OK(app->step_frame());
                }
            };
            const auto volume = [&]() {
                return CONJURE_REQUIRE_NOT_NULL(world.get<audio::audio_source>(speaker.value())).volume;
            };
            REQUIRE(api.audio_play(id) == 0);
            REQUIRE(api.audio_fade_to(id, 0.0f, 0.5f) == 0);
            frames(1);
            frames(15);
            CHECK(volume() == doctest::Approx(0.5f).epsilon(0.04));
            REQUIRE(api.audio_pause(id) == 0);
            frames(2);
            const f32 held = volume();
            frames(30);
            CHECK(volume() == held);
            REQUIRE(api.audio_resume(id) == 0);
            frames(20);
            CHECK(volume() == 0.0f);
            CHECK(api.audio_is_playing(id) == 1);
            REQUIRE(api.audio_fade_to(id, 4.0f, 0.25f) == 0);
            frames(20);
            CHECK(volume() == 2.0f);
            REQUIRE(api.audio_fade_to(id, 0.0f, 0.5f) == 0);
            frames(15);
            REQUIRE(api.audio_fade_to(id, 2.0f, 0.5f) == 0);
            frames(15);
            CHECK(volume() == doctest::Approx(1.5f).epsilon(0.04));
            world.get<audio::audio_source>(speaker.value())->volume = 0.75f;
            frames(20);
            CHECK(volume() == 0.75f);
            REQUIRE(api.audio_fade_to(id, 0.0f, 0.5f) == 0);
            REQUIRE(api.audio_stop(id) == 0);
            frames(3);
            REQUIRE(api.audio_play(id) == 0);
            frames(32);
            CHECK(volume() == 0.75f);
        }
        app->shutdown();
    }

    TEST_CASE("audio - fading without sound still validates and sets the target volume") {
        auto config = headless_config();
        config.audio.enabled = false;
        auto app = make_app(config);
        CONJURE_REQUIRE_OK(app->initialise());
        auto &api = CONJURE_REQUIRE_NOT_NULL(app->context().scripting).native_api();
        auto &world = *app->context().world;
        const auto entity = app->context().scenes->active().create_entity(core::string_id("silent"));
        CONJURE_REQUIRE_OK(entity);
        CONJURE_REQUIRE_OK(world.add<audio::audio_source>(*entity));
        const auto &source = CONJURE_REQUIRE_NOT_NULL(world.get<audio::audio_source>(*entity));
        CHECK(api.audio_fade_to(entity->to_u64(), 4.0f, 1.0f) == 0);
        CHECK(source.volume == 2.0f);
        CHECK(api.audio_fade_to(entity->to_u64(), 0.0f, -0.5f) == to_status(bindings_error::INVALID_ARGUMENT));
        CHECK(source.volume == 2.0f);
        CHECK(api.audio_fade_to(entity->to_u64(), -0.5f, 1.0f) == 0);
        CHECK(source.volume == 0.0f);
        app->shutdown();
    }

    TEST_CASE("audio - immediate fade clamps and invalid arguments leave the volume intact") {
        audio_fixture fixture = {};
        auto &api = fixture.base.api();
        const auto speaker = fixture.spawn_source();
        const u64 id = speaker.to_u64();
        const auto &source = CONJURE_REQUIRE_NOT_NULL(fixture.base.world.get<audio::audio_source>(speaker));
        REQUIRE(api.audio_fade_to(id, -1.0f, 0.0f) == 0);
        CHECK(source.volume == 0.0f);
        REQUIRE(api.audio_fade_to(id, 3.0f, 0.0f) == 0);
        CHECK(source.volume == 2.0f);
        const auto invalid = to_status(bindings_error::INVALID_ARGUMENT);
        CHECK(api.audio_fade_to(id, 1.0f, -0.1f) == invalid);
        CHECK(api.audio_fade_to(id, 1.0f, std::numeric_limits<float>::infinity()) == invalid);
        CHECK(api.audio_fade_to(id, std::numeric_limits<float>::quiet_NaN(), 0.0f) == invalid);
        CHECK(source.volume == 2.0f);
    }

    TEST_CASE("audio - play sets the request and the engine's sync starts a voice") {
        log_capture logs = {};
        std::unique_ptr<engine::application> app = make_app(headless_config());
        CONJURE_REQUIRE_OK(app->initialise());
        REQUIRE(app->context().audio != nullptr);
        REQUIRE(app->context().scripting != nullptr);
        conjure_native_api &api = app->context().scripting->native_api();

        // The clip lands in a secondary memory source of the application's manager.
        std::unique_ptr<assets::memory_asset_source> owned = std::make_unique<assets::memory_asset_source>();
        const std::vector<std::byte> wav = make_test_wav();
        const core::result<std::vector<std::byte>> cooked = audio::cook_clip(wav, audio::clip_import_settings{});
        CONJURE_REQUIRE_OK(cooked);
        assets::cooked_blob_header header = {};
        header.type = assets::asset_type_traits<audio::audio_clip>::id();
        header.typeVersion = 1;
        header.importerVersion = 1;
        header.id = test_uuid(3);
        owned->add(assets::make_cooked_blob(header, {}, cooked.value()), "assets://audio/tone.wav");
        app->context().assets->add_source(std::move(owned));
        {
            // The handle may not outlive the manager: pinning keeps the clip resident instead.
            const core::result<assets::asset_handle> loaded = app->context().assets->load_blocking(test_uuid(3));
            CONJURE_REQUIRE_OK(loaded);
            app->context().assets->pin(test_uuid(3), true);
        }

        const core::result<ecs::entity> speaker =
          app->context().scenes->active().create_entity(core::string_id("speaker"));
        CONJURE_REQUIRE_OK(speaker);
        audio::audio_source source = {};
        source.playOnStart = false;
        source.spatial = false;
        source.clip = app->context().assets->bind<audio::audio_clip>(test_uuid(3));
        CONJURE_REQUIRE_OK(app->context().world->add<audio::audio_source>(speaker.value(), source));

        CHECK(api.audio_is_playing(speaker.value().to_u64()) == 0);
        CHECK(api.audio_play(speaker.value().to_u64()) == 0);
        CHECK(
          app->context().world->get<audio::audio_source>(speaker.value())->playbackRequest
          == audio::audio_playback_request::PLAY
        );
        CONJURE_REQUIRE_OK(app->step_frame());
        const audio::audio_source *synced = app->context().world->get<audio::audio_source>(speaker.value());
        CHECK(synced->playbackRequest == audio::audio_playback_request::NONE);
        CHECK(synced->isPlaying);
        CHECK(api.audio_is_playing(speaker.value().to_u64()) == 1);
        CHECK(app->context().audio->active_voice_count() == 1);

        CHECK(api.audio_stop(speaker.value().to_u64()) == 0);
        CONJURE_REQUIRE_OK(app->step_frame());
        CONJURE_REQUIRE_OK(app->step_frame());
        CHECK(api.audio_is_playing(speaker.value().to_u64()) == 0);
        app->shutdown();
    }

    TEST_CASE("regression - code sweep F160: component_set over a playing source keeps its one voice") {
        // What C# AudioSource.Data = AudioSourceData.Default with the clip and Loop set does: the written value's
        // hidden fields (playback request, playing flag, voice handle) are zero, so writing them over the live ones
        // used to start a second voice and orphan the first.
        std::unique_ptr<engine::application> app = make_app(headless_config());
        CONJURE_REQUIRE_OK(app->initialise());
        REQUIRE(app->context().audio != nullptr);
        REQUIRE(app->context().scripting != nullptr);
        conjure_native_api &api = app->context().scripting->native_api();
        ecs::world &world = *app->context().world;

        std::unique_ptr<assets::memory_asset_source> owned = std::make_unique<assets::memory_asset_source>();
        const std::vector<std::byte> wav = make_test_wav();
        const core::result<std::vector<std::byte>> cooked = audio::cook_clip(wav, audio::clip_import_settings{});
        CONJURE_REQUIRE_OK(cooked);
        assets::cooked_blob_header header = {};
        header.type = assets::asset_type_traits<audio::audio_clip>::id();
        header.typeVersion = 1;
        header.importerVersion = 1;
        header.id = test_uuid(3);
        owned->add(assets::make_cooked_blob(header, {}, cooked.value()), "assets://audio/tone.wav");
        app->context().assets->add_source(std::move(owned));
        {
            const core::result<assets::asset_handle> loaded = app->context().assets->load_blocking(test_uuid(3));
            CONJURE_REQUIRE_OK(loaded);
            app->context().assets->pin(test_uuid(3), true);
        }

        const core::result<ecs::entity> speaker =
          app->context().scenes->active().create_entity(core::string_id("speaker"));
        CONJURE_REQUIRE_OK(speaker);
        audio::audio_source source = {};
        source.playOnStart = false;
        source.spatial = false;
        source.loop = true;
        source.clip = app->context().assets->bind<audio::audio_clip>(test_uuid(3));
        CONJURE_REQUIRE_OK(world.add<audio::audio_source>(speaker.value(), source));
        CHECK(api.audio_play(speaker.value().to_u64()) == 0);
        CONJURE_REQUIRE_OK(app->step_frame());
        REQUIRE(app->context().audio->active_voice_count() == 1);
        const audio::audio_source live = CONJURE_REQUIRE_NOT_NULL(world.get<audio::audio_source>(speaker.value()));
        REQUIRE(live.isPlaying);

        // A pause not yet applied leaves PAUSE in the live request, so keeping the request is told apart from
        // writing the value's NONE.
        CHECK(api.audio_pause(speaker.value().to_u64()) == 0);
        REQUIRE(CONJURE_REQUIRE_NOT_NULL(world.get<audio::audio_source>(speaker.value())).playbackRequest
          == audio::audio_playback_request::PAUSE);
        audio::audio_source written = live;
        written.playbackRequest = audio::audio_playback_request::NONE;
        written.isPlaying = false;
        written.handle = {};
        written.volume = 0.5f;
        const u32 typeId = world.registry().id_of<audio::audio_source>().value;
        CHECK(api.component_set(speaker.value().to_u64(), typeId, &written) == 1);
        const audio::audio_source &stored = CONJURE_REQUIRE_NOT_NULL(world.get<audio::audio_source>(speaker.value()));
        CHECK(stored.volume == 0.5f);                                   // the authored fields are written
        CHECK(stored.isPlaying);                                        // the engine's own are kept
        CHECK(stored.handle == live.handle);
        CHECK(stored.playbackRequest == audio::audio_playback_request::PAUSE);
        // The resume replaces the waiting pause before any frame, so the voice plays on.
        CHECK(api.audio_resume(speaker.value().to_u64()) == 0);

        for (u32 frame = 0; frame < 3; ++frame) {
            CONJURE_REQUIRE_OK(app->step_frame());
        }
        CHECK(app->context().audio->active_voice_count() == 1);
        CHECK(api.audio_is_playing(speaker.value().to_u64()) == 1);

        // One voice, so a stop silences the source.
        CHECK(api.audio_stop(speaker.value().to_u64()) == 0);
        CONJURE_REQUIRE_OK(app->step_frame());
        CONJURE_REQUIRE_OK(app->step_frame());
        CHECK(api.audio_is_playing(speaker.value().to_u64()) == 0);
        CHECK(app->context().audio->active_voice_count() == 0);
        app->shutdown();
    }

    TEST_CASE("regression - #428 Play sees the enabled state after a script query closes") {
        std::unique_ptr<engine::application> app = make_app(headless_config());
        CONJURE_REQUIRE_OK(app->initialise());
        auto &runtime = CONJURE_REQUIRE_NOT_NULL(app->context().scripting);
        conjure_native_api &api = runtime.native_api();
        scene::scene &active = app->context().scenes->active();
        const auto speaker = active.create_entity(core::string_id("speaker"));
        CONJURE_REQUIRE_OK(speaker);
        const u64 id = speaker.value().to_u64();
        const auto cooked = audio::cook_clip(make_test_wav(), audio::clip_import_settings{});
        CONJURE_REQUIRE_OK(cooked);
        const assets::cooked_blob_header header = {
            .type = assets::asset_type_traits<audio::audio_clip>::id(),
            .typeVersion = 1,
            .importerVersion = 1,
            .id = test_uuid(3)
        };
        auto memory = std::make_unique<assets::memory_asset_source>();
        memory->add(assets::make_cooked_blob(header, {}, cooked.value()), "assets://audio/tone.wav");
        app->context().assets->add_source(std::move(memory));
        {
            const auto loaded = app->context().assets->load_blocking(header.id);
            CONJURE_REQUIRE_OK(loaded);
            const audio::audio_source source = {
                .clip = app->context().assets->bind<audio::audio_clip>(header.id),
                .loop = true,
                .playOnStart = false
            };
            CONJURE_REQUIRE_OK(app->context().world->add<audio::audio_source>(speaker.value(), source));
            log_capture logs = {};
            CHECK(api.entity_set_enabled(id, 0) == 0);
            CHECK(api.audio_play(id) == 0);
            CONJURE_REQUIRE_OK(app->step_frame());
            CHECK(api.audio_is_playing(id) == 0);
            CHECK(logs.count(core::log_level::WARN) == 1);
            CHECK(api.audio_play(id) == 0);
            CONJURE_REQUIRE_OK(app->step_frame());
            CHECK(api.audio_is_playing(id) == 0);
            CHECK(logs.count(core::log_level::WARN) == 1);

            auto &host = static_cast<scripting::null_script_host &>(runtime.host());
            const u32 type = active.ids().localTransform.value;
            const auto insideQuery = [&](const auto &body) {
                bool queued = false;
                host.set_phase_hook([&](scripting::script_phase, f32) {
                    conjure_query_scope scope = {};
                    if (api.query_begin(&type, 1, nullptr, 0, &scope) != 0) {
                        return;
                    }
                    body();
                    api.query_end(scope.scope_id);
                    queued = true;
                });
                runtime.run_phase(scripting::script_phase::UPDATE, 1.0f / 60.0f);
                host.set_phase_hook({});
                REQUIRE(queued);
            };
            insideQuery([&] {
                CHECK(api.entity_set_enabled(id, 1) == 0);
                CHECK(api.entity_is_enabled(id) == 0);
                CHECK(api.audio_play(id) == 0);
            });
            CONJURE_REQUIRE_OK(app->step_frame());
            CHECK(api.audio_is_playing(id) == 1);
            CHECK(logs.count(core::log_level::WARN) == 1);

            // Object switches have no per-toggle observer. Both routes leave the same loop at SYNC.
            const auto voice = [&] {
                const auto *live = app->context().world->get<audio::audio_source>(speaker.value());
                return CONJURE_REQUIRE_NOT_NULL(live).handle.voice;
            };
            const audio::voice_id first = voice();
            CHECK(api.entity_set_enabled(id, 0) == 0);
            CHECK(api.entity_set_enabled(id, 1) == 0);
            CONJURE_REQUIRE_OK(app->step_frame());
            CHECK(voice() == first);
            insideQuery([&] {
                CHECK(api.entity_set_enabled(id, 0) == 0);
                CHECK(api.entity_set_enabled(id, 1) == 0);
            });
            CONJURE_REQUIRE_OK(app->step_frame());
            CHECK(voice() == first);
            CHECK(api.entity_set_enabled(id, 0) == 0);
            CONJURE_REQUIRE_OK(app->step_frame());
            CHECK(api.audio_is_playing(id) == 0);
            CHECK(api.entity_set_enabled(id, 1) == 0);
            CHECK(api.audio_play(id) == 0);
            CONJURE_REQUIRE_OK(app->step_frame());
            CHECK(api.audio_is_playing(id) == 1);
            CHECK(voice() != first);
        }
        app->shutdown();
    }

    TEST_CASE("regression - #428 PlayOneShot in UPDATE respects the last listener switching off") {
        std::unique_ptr<engine::application> app = make_app(headless_config());
        CONJURE_REQUIRE_OK(app->initialise());
        auto &runtime = CONJURE_REQUIRE_NOT_NULL(app->context().scripting);
        auto &host = static_cast<scripting::null_script_host &>(runtime.host());
        conjure_native_api &api = runtime.native_api();
        auto &engineAudio = CONJURE_REQUIRE_NOT_NULL(app->context().audio);
        auto &backend = CONJURE_REQUIRE_NOT_NULL(engineAudio.null_backend_instance());
        const auto ears = app->context().scenes->active().create_entity(core::string_id("ears"));
        CONJURE_REQUIRE_OK(ears);
        CONJURE_REQUIRE_OK(app->context().world->add<audio::audio_listener>(ears.value()));
        const auto cooked = audio::cook_clip(make_test_wav(), audio::clip_import_settings{});
        CONJURE_REQUIRE_OK(cooked);
        const assets::cooked_blob_header header = {
            .type = assets::asset_type_traits<audio::audio_clip>::id(),
            .typeVersion = 1,
            .importerVersion = 1,
            .id = test_uuid(3)
        };
        auto memory = std::make_unique<assets::memory_asset_source>();
        memory->add(assets::make_cooked_blob(header, {}, cooked.value()), "assets://audio/tone.wav");
        app->context().assets->add_source(std::move(memory));
        {
            const auto loaded = app->context().assets->load_blocking(header.id);
            CONJURE_REQUIRE_OK(loaded);
            const conjure_uuid clip = uuid_of(header.id);
            CONJURE_REQUIRE_OK(app->step_frame());
            REQUIRE(engineAudio.listener().gain == 1.0f);
            bool sameUpdate = false;
            SUBCASE("the listener was off at the last SYNC") {
                REQUIRE(api.entity_set_enabled(ears.value().to_u64(), 0) == 0);
                CONJURE_REQUIRE_OK(app->step_frame());
                REQUIRE(engineAudio.listener().gain == 0.0f);
            }
            SUBCASE("the script switches it off and plays in the same UPDATE") {
                sameUpdate = true;
            }
            bool called = false;
            host.set_phase_hook([&](scripting::script_phase phase, f32) {
                if (phase != scripting::script_phase::UPDATE) {
                    return;
                }
                if (sameUpdate) {
                    CHECK(api.entity_set_enabled(ears.value().to_u64(), 0) == 0);
                }
                CHECK(api.audio_play_one_shot(&clip, nullptr, 1.0f, 1.0f, 0) == 0);
                called = true;
            });
            CONJURE_REQUIRE_OK(app->step_frame());
            host.set_phase_hook({});
            REQUIRE(called);
            REQUIRE(engineAudio.listener().gain == 0.0f);
            // With the switch and PlayOneShot in the same UPDATE, the first render after SYNC
            // may still play in full. The second begins with the 5 ms fade and ends silent.
            // From the third on every sample is zero. A call after a muting SYNC starts silent
            // and must stay silent for the whole one-shot (4800 frames at 48 kHz).
            backend.set_capture_frames(800);
            for (u32 update = 1; update <= 6; ++update) {
                CAPTURE(update);
                const u64 before = backend.stats().framesRendered;
                CONJURE_REQUIRE_OK(app->step_frame());
                REQUIRE(backend.stats().framesRendered == before + 800);
                if (update < 6) {
                    CHECK(engineAudio.active_voice_count() == 1);
                }
                const auto samples = backend.captured();
                REQUIRE(samples.size() == 800 * audio::MIX_CHANNELS);
                if (sameUpdate && update == 1) {
                    continue;
                }
                const usize fadeFrames = sameUpdate && update == 2 ? 240u : 0u;
                const auto silent = samples.subspan(fadeFrames * audio::MIX_CHANNELS);
                CHECK(std::all_of(silent.begin(), silent.end(), [](f32 sample) {
                    return sample == 0.0f;
                }));
            }
        }
        app->shutdown();
    }

    TEST_CASE("audio - stop, pause and resume write their requests") {
        audio_fixture fixture = {};
        conjure_native_api &api = fixture.base.api();
        const ecs::entity speaker = fixture.spawn_source();
        audio::audio_source *source = fixture.base.world.get<audio::audio_source>(speaker);
        CHECK(api.audio_play(speaker.to_u64()) == 0);
        CHECK(source->playbackRequest == audio::audio_playback_request::PLAY);
        CHECK(api.audio_pause(speaker.to_u64()) == 0);
        CHECK(source->playbackRequest == audio::audio_playback_request::PAUSE);
        CHECK(api.audio_resume(speaker.to_u64()) == 0);
        CHECK(source->playbackRequest == audio::audio_playback_request::RESUME);
        CHECK(api.audio_stop(speaker.to_u64()) == 0);
        CHECK(source->playbackRequest == audio::audio_playback_request::STOP);
        CHECK(api.audio_play(999) == to_status(bindings_error::ENTITY_NOT_ALIVE));
        CHECK(api.audio_stop(0) == to_status(bindings_error::ENTITY_NOT_ALIVE));
    }

    TEST_CASE("audio - a source that is switched off takes every request, and the engine's sync decides") {
        audio_fixture fixture = {};
        conjure_native_api &api = fixture.base.api();
        const ecs::entity speaker = fixture.spawn_source();
        const ecs::component_id sourceId = fixture.base.registry.id_of<audio::audio_source>();
        CONJURE_REQUIRE_OK(fixture.base.world.set_component_enabled(speaker, sourceId, false));
        CHECK(api.audio_is_playing(speaker.to_u64()) == 0);
        CHECK(api.audio_play(speaker.to_u64()) == 0);
        CHECK(api.audio_stop(speaker.to_u64()) == 0);
        CHECK(api.audio_play(speaker.to_u64()) == 0);
        // Switched on before the next sync, the request is still there.
        CONJURE_REQUIRE_OK(fixture.base.world.set_component_enabled(speaker, sourceId, true));
        const audio::audio_source *source = fixture.base.world.get<audio::audio_source>(speaker);
        REQUIRE(source != nullptr);
        CHECK(source->playbackRequest == audio::audio_playback_request::PLAY);
    }

    TEST_CASE("audio - is_playing reflects the previous sync") {
        audio_fixture fixture = {};
        conjure_native_api &api = fixture.base.api();
        const ecs::entity speaker = fixture.spawn_source();
        CHECK(api.audio_is_playing(speaker.to_u64()) == 0);
        fixture.base.world.get<audio::audio_source>(speaker)->isPlaying = true;      // what engine.audio_sync writes
        CHECK(api.audio_is_playing(speaker.to_u64()) == 1);
        CHECK(api.audio_is_playing(999) == to_status(bindings_error::ENTITY_NOT_ALIVE));
    }

    TEST_CASE("audio - a one-shot requires a loaded clip") {
        audio_fixture fixture = {};
        conjure_native_api &api = fixture.base.api();
        const conjure_uuid clip = uuid_of(fixture.clip);
        CHECK(api.audio_play_one_shot(&clip, nullptr, 1.0f, 1.0f, 0) == to_status(bindings_error::ASSET_NOT_LOADED));
        fixture.base.load_now(fixture.clip);
        CHECK(api.audio_play_one_shot(&clip, nullptr, 0.8f, 1.0f, 0) == 0);
        CHECK(fixture.base.audio->active_voice_count() == 1);
        const conjure_vec3 position = {1.0f, 0.0f, 0.0f};
        CHECK(api.audio_play_one_shot(&clip, &position, 1.0f, 1.0f, core::hash::fnv1a64("music")) == 0);
        CHECK(fixture.base.audio->active_voice_count() == 2);
        // A position with a NaN or infinite part is refused before any voice starts.
        const float nan = std::numeric_limits<float>::quiet_NaN();
        const float infinity = std::numeric_limits<float>::infinity();
        for (const conjure_vec3 &bad : {conjure_vec3{nan, 0.0f, 0.0f}, conjure_vec3{0.0f, infinity, 0.0f},
                                        conjure_vec3{0.0f, 0.0f, -infinity}}) {
            CHECK(api.audio_play_one_shot(&clip, &bad, 1.0f, 1.0f, 0) == to_status(bindings_error::INVALID_ARGUMENT));
        }
        CHECK(fixture.base.audio->active_voice_count() == 2);
        CHECK(
          api.audio_play_one_shot(&clip, nullptr, 1.0f, 1.0f, core::hash::fnv1a64("nope"))
          == to_status(bindings_error::NOT_FOUND)
        );
        CHECK(api.audio_play_one_shot(nullptr, nullptr, 1.0f, 1.0f, 0) == to_status(bindings_error::INVALID_ARGUMENT));
        const conjure_uuid null = {};
        CHECK(api.audio_play_one_shot(&null, nullptr, 1.0f, 1.0f, 0) == to_status(bindings_error::INVALID_ARGUMENT));
        const conjure_uuid unknown = uuid_of(test_uuid(80));
        const u32 slotsBefore = fixture.base.assets.stats().slots;
        CHECK(api.audio_play_one_shot(&unknown, nullptr, 1.0f, 1.0f, 0) == to_status(bindings_error::ASSET_NOT_LOADED));
        float seconds = 0.0f;
        CHECK(api.audio_clip_duration(&unknown, &seconds) == to_status(bindings_error::ASSET_NOT_LOADED));
        CHECK(fixture.base.assets.stats().slots == slotsBefore);       // a read never binds a slot (05)
        // The voices are one-shots: the engine releases them when they end.
        for (u32 frame = 0; frame < 12; ++frame) {
            fixture.base.audio->update(1.0f / 60.0f);
            fixture.base.audio->end_frame();
        }
        CHECK(fixture.base.audio->active_voice_count() == 0);
    }

    TEST_CASE("audio - a group pause holds new voices and respects a separate child pause") {
        audio_fixture fixture = {};
        auto &api = fixture.base.api();
        auto &engine = *fixture.base.audio;
        const auto parent = core::string_id("music");
        const auto child = core::string_id("drums");
        REQUIRE(api.audio_set_group_paused(core::hash::fnv1a64("music"), 1) == 0);
        audio::group_desc desc = {};
        desc.name = child;
        desc.parent = engine.find_group(parent);
        const auto created = engine.create_group(desc);
        CONJURE_REQUIRE_OK(created);
        REQUIRE(engine.group(created.value())->effectivePaused);
        const auto loaded = fixture.base.assets.load_blocking(fixture.clip);
        CONJURE_REQUIRE_OK(loaded);
        const auto clip = fixture.base.assets.bind<audio::audio_clip>(fixture.clip);
        audio::play_params params = {};
        params.loop = true;
        params.retain = true;
        params.group = created.value();
        const auto started = engine.play(clip, params);
        CONJURE_REQUIRE_OK(started);
        engine.update(0.02f);
        CHECK(engine.voice(started.value())->cursorFrames == 0);
        REQUIRE(api.audio_set_group_paused(core::hash::fnv1a64("drums"), 1) == 0);
        REQUIRE(api.audio_set_group_paused(core::hash::fnv1a64("music"), 0) == 0);
        engine.update(0.02f);
        CHECK(engine.voice(started.value())->cursorFrames == 0);
        REQUIRE(api.audio_set_group_paused(core::hash::fnv1a64("drums"), 0) == 0);
        engine.update(0.02f);
        CHECK(engine.voice(started.value())->cursorFrames > 0);
        CHECK(api.audio_set_group_paused(core::hash::fnv1a64("absent"), 1) == to_status(bindings_error::NOT_FOUND));
        engine.release(started.value());
    }

    TEST_CASE("audio - group and master gain roundtrip") {
        audio_fixture fixture = {};
        conjure_native_api &api = fixture.base.api();
        float gain = 0.0f;
        CHECK(api.audio_get_master_gain(&gain) == 0);
        CHECK(gain == 1.0f);
        CHECK(api.audio_set_master_gain(0.25f) == 0);
        CHECK(api.audio_get_master_gain(&gain) == 0);
        CHECK(gain == 0.25f);
        const uint64_t music = core::hash::fnv1a64("music");
        CHECK(api.audio_get_group_gain(music, &gain) == 0);
        CHECK(gain == 0.5f);
        CHECK(api.audio_set_group_gain(music, 0.75f) == 0);
        CHECK(api.audio_get_group_gain(music, &gain) == 0);
        CHECK(gain == 0.75f);
        CHECK(api.audio_get_group_gain(0, &gain) == 0);                // 0 = master
        CHECK(gain == 0.25f);
        CHECK(api.audio_set_group_gain(core::hash::fnv1a64("nope"), 1.0f) == to_status(bindings_error::NOT_FOUND));
        CHECK(api.audio_get_group_gain(core::hash::fnv1a64("nope"), &gain) == to_status(bindings_error::NOT_FOUND));
        CHECK(api.audio_get_group_gain(music, nullptr) == to_status(bindings_error::INVALID_ARGUMENT));
        CHECK(api.audio_get_master_gain(nullptr) == to_status(bindings_error::INVALID_ARGUMENT));
        CHECK(
          api.audio_set_master_gain(std::numeric_limits<float>::quiet_NaN())
          == to_status(bindings_error::INVALID_ARGUMENT)
        );
    }

    TEST_CASE("audio - clip_duration comes from the payload") {
        audio_fixture fixture = {};
        conjure_native_api &api = fixture.base.api();
        const conjure_uuid clip = uuid_of(fixture.clip);
        float seconds = 0.0f;
        CHECK(api.audio_clip_duration(&clip, &seconds) == to_status(bindings_error::ASSET_NOT_LOADED));
        fixture.base.load_now(fixture.clip);
        CHECK(api.audio_clip_duration(&clip, &seconds) == 0);
        CONJURE_CHECK_APPROX(seconds, 0.1f);
        CHECK(api.audio_clip_duration(&clip, nullptr) == to_status(bindings_error::INVALID_ARGUMENT));
        CHECK(api.audio_clip_duration(nullptr, &seconds) == to_status(bindings_error::INVALID_ARGUMENT));
    }

    TEST_CASE("audio - an entity without a source is COMPONENT_MISSING") {
        audio_fixture fixture = {};
        conjure_native_api &api = fixture.base.api();
        const ecs::entity plain = fixture.base.create("plain");
        CHECK(api.audio_play(plain.to_u64()) == to_status(bindings_error::COMPONENT_MISSING));
        CHECK(last_error_message() == "audio_play: audio_source");
        CHECK(api.audio_is_playing(plain.to_u64()) == to_status(bindings_error::COMPONENT_MISSING));
        CHECK(api.audio_pause(plain.to_u64()) == to_status(bindings_error::COMPONENT_MISSING));
    }

    TEST_CASE("audio - without an audio engine every entry is NOT_SUPPORTED") {
        bare_fixture fixture = {};
        conjure_native_api &api = fixture.api();
        float gain = 0.0f;
        CHECK(api.audio_get_master_gain(&gain) == to_status(bindings_error::NOT_SUPPORTED));
        CHECK(api.audio_play(1) == to_status(bindings_error::NOT_SUPPORTED));
        CHECK(last_error_message() == "audio_play: subsystem unavailable");
    }
}
