#include "conjure/testing/doctest.h"

#if defined(CONJURE_WITH_AUDIO) && CONJURE_WITH_AUDIO

#include "editor_test_support.h"
#include "kit/support/kit_test_support.h"
#include "ui/draw_test_support.h"
#include "ui/panel_test_support.h"

#include "editor/ui/panels/sound_preview.h"

#include "conjure/assets/asset_cache.h"
#include "conjure/assets/asset_database.h"
#include "conjure/audio/audio_engine.h"
#include "conjure/audio/clip_asset.h"
#include "conjure/audio/null_backend.h"
#include "conjure/core/json/document.h"
#include "conjure/editor/editor_context.h"
#include "conjure/editor/kit/kit_context.h"
#include "conjure/editor/kit/record.h"
#include "conjure/editor/play_controller.h"
#include "conjure/editor/ui/imgui_frame_scope.h"
#include "conjure/editor/ui/panels/asset_properties_panel.h"
#include "conjure/editor/undo_stack.h"
#include "conjure/engine/engine_context.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace conjure;
using namespace conjure::editor;
using namespace conjure::editor::ui;

namespace {
    // The null device gets silence in the first half and a constant sample in the
    // second. Its output distinguishes a real seek, mute or pause from a moved cursor.
    std::string stepped_wave(const std::filesystem::path &path, f64 seconds = 1.0) {
        (void) editor_test::write_silent_wav(path, seconds);
        auto wav = editor_test::read_text_file(path);
        REQUIRE(wav.size() > 16000);
        std::fill(wav.end() - 8000, wav.end(), '\x20');
        editor_test::write_file_with_folders(path, wav);
        return wav;
    }

    struct listening_view {
        editor_test::headless_editor editor{editor_test::one_worker_options()};
        imgui_frame_scope scope{editor_ui_test::display_size()};
        editor_test::ui_kit uiKit{};
        asset_properties_panel properties{};
        std::unique_ptr<asset_properties_panel> panel = {};
        const std::filesystem::path file = editor.project_directory() / "assets" / "bell.wav";

        explicit listening_view(bool stream = false) {
            REQUIRE(mixer().null_backend_instance() != nullptr);
            if (stream) {
                (void) editor_test::write_silent_wav(file, 1.0);
            } else {
                (void) stepped_wave(file);
            }
            reimport(stream);
            const auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
            const auto id = database.find_by_path("assets://bell.wav");
            REQUIRE(id.has_value());
            panel = std::make_unique<asset_properties_panel>(properties, *id,
              asset_properties_panel::preview_kind::SOUND);
        }

        void reimport(bool stream) {
            const auto options = core::json::object({{"storage", stream ? "streamed" : "pcm"}});
            (void) editor.ok("asset.import", core::json::object({{"source", "bell.wav"}, {"options", options}}));
        }

        audio::audio_engine &mixer() {
            return CONJURE_REQUIRE_NOT_NULL(editor.context().engine_context().audio);
        }

        void frame() {
            editor_ui_test::draw_kit_panel(editor, *panel, scope);
        }

        const kit::frame_record &record() {
            return uiKit.kit().record();
        }

        void ready() {
            REQUIRE(editor_test::step_until([&] { frame(); }, [&] {
                return record().find("sound_wave") && record().find("normalize_value");
            }));
            CHECK_FALSE(CONJURE_REQUIRE_NOT_NULL(record().find("sound_play")).has(kit::item_state_flags::DISABLED));
        }

        void click(std::string_view key) {
            const auto id = CONJURE_REQUIRE_NOT_NULL(record().find(key)).id;
            editor_ui_test::draw_kit_panel(editor, *panel, scope, id);
            frame();
        }

        void drag(std::string_view key, f32 from, f32 to) {
            const auto bounds = CONJURE_REQUIRE_NOT_NULL(record().find(key)).bounds;
            const auto move = [&](f32 part, bool down) {
                scope.set_mouse({bounds.min.x + part * bounds.width(), bounds.centre().y}, down);
                frame();
            };
            move(from, false);
            move(from, true);
            move(to, true);
            move(to, false);
        }

        // Advance the null mixer through any gain ramp. The last block hears the new level.
        f32 level() {
            auto &output = CONJURE_REQUIRE_NOT_NULL(mixer().null_backend_instance());
            output.set_capture_frames(128);
            mixer().update(0.025f);
            REQUIRE_FALSE(output.captured().empty());
            f32 peak = 0.0f;
            for (const f32 sample : output.captured()) {
                peak = std::max(peak, std::abs(sample));
            }
            return peak;
        }
    };
}

TEST_SUITE("editor/ui/panels/sound_tab") {
    TEST_CASE("sound_tab - stereo peaks cover both extremes and the very last partial block") {
        std::vector<f32> samples(2 * (sound_waveform::MAX_PEAKS + 1), 0.0f);
        samples[0] = -0.75f;
        samples[2] = 0.5f;
        samples.back() = 0.875f;
        const auto clip = audio::make_pcm_clip(std::make_shared<audio::pcm_buffer>(
          audio::audio_format{.sampleRate = 48000, .channels = 2}, std::move(samples)
        ));
        sound_waveform wave = {};
        std::atomic<bool> cancel = false;
        REQUIRE(wave.scan(clip, cancel));
        for (const auto &channel : wave.channels) {
            REQUIRE_FALSE(channel.empty());
            CHECK(channel.size() <= sound_waveform::MAX_PEAKS);
        }
        CHECK(wave.channels[0].front().low == -0.75f);
        CHECK(wave.channels[0].front().high == 0.5f);
        CHECK(wave.channels[1].front().low == 0.0f);
        CHECK(wave.channels[1].front().high == 0.0f);
        CHECK(wave.channels[1].back().high == 0.875f);
        CHECK(wave.channels[0].back().high == 0.0f);
        cancel.store(true);
        CHECK_FALSE(wave.scan(clip, cancel));
        cancel.store(false);
        CHECK_FALSE(wave.scan({}, cancel));
    }

    TEST_CASE("sound_tab - streamed mono peaks include late samples and leave the clip encoded") {
        editor_test::headless_editor editor = {};
        const auto wav = stepped_wave(editor.project_directory() / "assets" / "steps.wav", 2.0);
        audio::clip_import_settings settings = {};
        settings.storage = audio::clip_storage_setting::STREAMED;
        const auto cooked = audio::cook_clip(std::as_bytes(std::span(wav)), settings);
        REQUIRE(cooked.has_value());
        const auto clip = audio::load_clip_blob(*cooked);
        REQUIRE(clip.has_value());
        sound_waveform peaks = {};
        std::atomic<bool> cancel = false;
        REQUIRE(peaks.scan(*clip, cancel));
        CHECK(clip->is_streamed());
        CHECK(clip->pcm == nullptr);
        CHECK(peaks.channels[1].empty());
        REQUIRE_FALSE(peaks.channels[0].empty());
        CHECK(peaks.channels[0].front().high == 0.0f);
        CHECK(peaks.channels[0].back().high > 0.2f);
    }

    TEST_CASE("sound_tab - seek and volume reach only the listening voice and leave the import untouched") {
        listening_view view;
        view.ready();
        auto &context = view.editor.context();
        const auto wav = editor_test::read_text_file(view.file);
        const auto settings = view.file.parent_path() / "bell.wav.meta";
        const auto meta = editor_test::read_text_file(settings);
        const auto entries = context.undo().size();
        const bool dirty = context.scene_dirty();
        const auto group = view.mixer().group(audio::MASTER_GROUP);
        REQUIRE(group.has_value());
        const f32 gain = group->gain;
        view.drag("sound_wave", 0.25f, 0.75f);
        view.click("sound_play");
        CHECK(view.mixer().active_voice_count() == 1);
        const auto level = view.level();
        REQUIRE(level > 0.01f);
        view.drag("sound_volume", 0.75f, -0.1f);
        CHECK(view.level() == 0.0f);
        view.drag("sound_volume", 0.1f, 1.2f);
        CHECK(view.level() > level);
        view.drag("sound_seek", 0.75f, 0.25f);
        CHECK(view.level() == 0.0f);
        view.drag("sound_wave", 0.7f, 0.7f);
        CHECK(view.level() > 0.01f);
        view.click("sound_play");
        CHECK(view.level() == 0.0f);
        CHECK(view.mixer().active_voice_count() == 1);
        view.click("sound_play");
        CHECK(view.level() > 0.01f);
        CHECK(view.mixer().active_voice_count() == 1);
        const auto after = view.mixer().group(audio::MASTER_GROUP);
        REQUIRE(after.has_value());
        CHECK(after->gain == gain);
        CHECK(editor_test::read_text_file(view.file) == wav);
        CHECK(editor_test::read_text_file(settings) == meta);
        CHECK(context.undo().size() == entries);
        CHECK(context.scene_dirty() == dirty);
        CHECK(view.panel->waiting_files(context).empty());
    }

    TEST_CASE("sound_tab - independent positions and gains survive closing the other tab") {
        editor_test::headless_editor editor = {};
        auto &context = editor.context();
        auto &mixer = CONJURE_REQUIRE_NOT_NULL(context.engine_context().audio);
        REQUIRE(mixer.null_backend_instance() != nullptr);
        const auto clip = audio::make_pcm_clip(std::make_shared<audio::pcm_buffer>(
          audio::audio_format{.sampleRate = 48000, .channels = 1}, std::vector<f32>(48000)
        ));
        sound_player first = {};
        sound_player second = {};
        first.seek(0.625, clip.duration_seconds());
        first.volume(0.25f);
        first.loop(true);
        REQUIRE(first.play(context, clip));
        REQUIRE(second.play(context, clip));
        first.update(clip.info);
        second.update(clip.info);
        CHECK(first.position() == doctest::Approx(0.625));
        CHECK(second.position() == 0.0);
        CHECK(first.volume() == 0.25f);
        CHECK(second.volume() == 0.65f);
        CHECK(first.looping());
        CHECK_FALSE(second.looping());
        CHECK(mixer.active_voice_count() == 2);
        first.stop();
        mixer.update(0.05f);
        second.update(clip.info);
        CHECK(mixer.active_voice_count() == 1);
        CHECK(second.playing());
        CHECK(second.position() > 0.0);
        CHECK(first.position() == 0.0);
    }

    TEST_CASE("sound_tab - changing Loop on a live voice wraps then lets it end") {
        listening_view view;
        view.ready();
        view.click("sound_play");
        view.click("sound_loop");
        view.mixer().update(1.125f);
        view.frame();
        CHECK(view.mixer().active_voice_count() == 1);
        CHECK(view.record().text_of(CONJURE_REQUIRE_NOT_NULL(view.record().find("sound_play"))) == "Pause");
        view.click("sound_loop");
        view.mixer().update(1.125f);
        view.frame();
        CHECK(view.mixer().active_voice_count() == 0);
        CHECK(view.record().text_of(CONJURE_REQUIRE_NOT_NULL(view.record().find("sound_play"))) == "Play");
    }

    TEST_CASE("sound_tab - closing or replacing an import ends even a covered tab's listening voice") {
        listening_view view;
        view.ready();
        view.click("sound_loop");
        view.click("sound_play");
        view.mixer().update(1.125f);
        REQUIRE(view.mixer().active_voice_count() == 1);
        SUBCASE("close with a paused voice") {
            view.click("sound_play");
            view.panel->set_open(false);
        }
        SUBCASE("replace the import while covered") {
            view.reimport(true);
        }
        view.panel->update(view.editor.context());
        view.mixer().update(0.05f);
        CHECK(view.mixer().active_voice_count() == 0);
        if (view.panel->is_open()) {
            view.ready();
            // A worker reads how the new import is stored. The old settings stay until then.
            CHECK(editor_test::step_until([&] { view.frame(); }, [&] { return view.panel->icon() == "tile.music"; }));
        }
    }

    TEST_CASE("sound_tab - Play and engine release stop every preview before another UI frame") {
        listening_view view;
        view.ready();
        view.click("sound_loop");
        view.click("sound_play");
        auto &context = view.editor.context();
        auto &mixer = view.mixer();
        REQUIRE(mixer.active_voice_count() == 1);
        SUBCASE("Play and Stop without a draw between them") {
            CONJURE_REQUIRE_OK(context.play().start());
            mixer.update(0.05f);
            CHECK(mixer.active_voice_count() == 0);
            CONJURE_REQUIRE_OK(context.play().stop());
            view.frame();
            CHECK(CONJURE_REQUIRE_NOT_NULL(view.record().find("sound_play")).has(kit::item_state_flags::DISABLED));
            context.play().tick();
            view.frame();
            CHECK_FALSE(CONJURE_REQUIRE_NOT_NULL(view.record().find("sound_play")).has(
              kit::item_state_flags::DISABLED
            ));
            CHECK(view.record().text_of(CONJURE_REQUIRE_NOT_NULL(view.record().find("sound_play"))) == "Play");
        }
        SUBCASE("Play while paused") {
            view.click("sound_play");
            (void) view.editor.ok("play.start");
            view.frame();
            CHECK(CONJURE_REQUIRE_NOT_NULL(view.record().find("sound_play")).has(kit::item_state_flags::DISABLED));
            (void) view.editor.ok("play.stop");
        }
        SUBCASE("release with the tab still open") {
            context.release_engine_work();
        }
        mixer.update(0.05f);
        CHECK(mixer.active_voice_count() == 0);
    }

    TEST_CASE("sound_tab - a missing import reports the problem instead of playing the source") {
        listening_view view;
        const auto &database = CONJURE_REQUIRE_NOT_NULL(view.editor.context().asset_database());
        const auto &cache = CONJURE_REQUIRE_NOT_NULL(database.cache());
        CONJURE_REQUIRE_OK(cache.remove(view.panel->shown()));
        REQUIRE(editor_test::step_until([&] { view.frame(); }, [&] {
            const auto *status = view.record().find("sound_wait");
            return status && view.record().text_of(*status).starts_with("Could not read the imported sound.");
        }));
        CHECK(view.record().find("sound_wave") == nullptr);
        CHECK(CONJURE_REQUIRE_NOT_NULL(view.record().find("sound_play")).has(kit::item_state_flags::DISABLED));
        CHECK(view.mixer().active_voice_count() == 0);
        CHECK_FALSE(editor_test::read_text_file(view.file).empty());
    }

    TEST_CASE("sound_tab - a streamed voice can be closed while it primes") {
        listening_view view(true);
        view.ready();
        CHECK(view.panel->icon() == "tile.music");
        view.click("sound_play");
        REQUIRE(view.mixer().active_voice_count() == 1);
        view.panel.reset();
        view.mixer().update(0.05f);
        CHECK(view.mixer().active_voice_count() == 0);
    }

    TEST_CASE("sound_tab - a superseded streamed read cannot replace the next waveform") {
        listening_view view(true);
        view.frame();
        (void) stepped_wave(view.file);
        view.reimport(false);
        view.ready();
        CHECK(view.panel->icon() == "tile.sound");
        view.drag("sound_wave", 0.7f, 0.7f);
        view.click("sound_play");
        CHECK(view.level() > 0.01f);
    }
}

#endif
