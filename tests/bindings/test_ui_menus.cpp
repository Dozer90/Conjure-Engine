#include "conjure/testing/doctest.h"

#include "conjure/testing/approx.h"
#include "conjure/testing/log_capture.h"
#include "conjure/testing/test_environment.h"
#include "bindings_test_support.h"
#include "ui_test_support.h"

#include "conjure/core/log.h"
#include "conjure/core/math.h"
#include "conjure/core/types.h"
#include "conjure/engine/application.h"
#include "conjure/engine/engine_context.h"
#include "conjure/platform/event.h"
#include "conjure/platform/null_backend.h"
#include "conjure/platform/window.h"
#include "conjure/scripting/script_runtime.h"
#include "conjure/ui/ui_document.h"
#include "conjure/ui/ui_registry.h"
#include "conjure/ui/ui_runtime.h"
#include "engine/subsystems/ui_subsystem.h"

#if defined(CONJURE_WITH_AUDIO) && CONJURE_WITH_AUDIO
    #include "conjure/audio/audio_engine.h"
    #include "conjure/audio/mix_groups.h"
    #include "conjure/core/string_id.h"
#endif

#include <string>
#include <string_view>
#include <vector>

// Exercise the authored menu example with the null window, the application's real input pump, and the CLR.
// The registry loads before GameFlow subscribes. Two steps let a change publish and reach its handler.
using namespace conjure;
using namespace conjure::testing;

namespace {
    using menu_key = platform::key;
    using menu_pad = platform::gamepad_button;
    using menu_edge = platform::button_action;

    struct menu_session {
        ui::testing::ui_import_fixture importer = {};
        std::vector<ui::ui_document> documents = {};
        bindings_test::managed_app game = {};
        engine::application &app = game.app();
        ui::ui_runtime &runtime = CONJURE_REQUIRE_NOT_NULL(app.context().ui);
        platform::window &window = CONJURE_REQUIRE_NOT_NULL(app.context().window);
        platform::null_backend &events = CONJURE_REQUIRE_NOT_NULL(window.as_null());
        scripting::script_entry_id flow = {};
        scripting::script_entry_id observer = {};

        menu_session() :
            menu_session(false) {}

        explicit menu_session(bool shortRound, [[maybe_unused]] bool addMusic = true) {
            std::vector<ui::ui_diagnostic> diagnostics = {};
            const auto registry = ui::parse_registry_document(
              ui::testing::read_fixture("menus/project.uiregistry.json"), diagnostics
            );
            CONJURE_REQUIRE_OK(registry);
            REQUIRE(registry.value().instances.size() == 5);
            documents.reserve(registry.value().instances.size());
            constexpr std::string_view ROOT = "assets://ui/";
            for (const auto &entry : registry.value().instances) {
                REQUIRE(entry.create == ui::registry_create::STARTUP);
                REQUIRE(entry.asset.starts_with(ROOT));
                const std::string file = entry.asset.substr(ROOT.size());
                const auto cooked = importer.cook(file, ui::testing::read_fixture("menus/" + file));
                const auto loaded = importer.load<ui::ui_document>(cooked.payload);
                CONJURE_REQUIRE_OK(loaded);
                documents.push_back(loaded.value());
                const auto instance = runtime.create_instance(ui::GAME_CONTEXT, documents.back());
                CONJURE_REQUIRE_OK(instance);
                CONJURE_REQUIRE_OK(runtime.register_instance(ui::GAME_CONTEXT, entry.name, instance.value()));
            }
            auto *router = engine::ui_subsystem::find(app.subsystems());
            REQUIRE(router != nullptr);
            app.set_ui_event_router(router);
            events.push_event(platform::gamepad_connection_event{0, true});
#if defined(CONJURE_WITH_AUDIO) && CONJURE_WITH_AUDIO
            if (addMusic) {
                auto &audioEngine = CONJURE_REQUIRE_NOT_NULL(app.context().audio);
                audio::group_desc music = {};
                music.name = core::string_id::intern("Music");
                CONJURE_REQUIRE_OK(audioEngine.create_group(music));
            }
#endif
            flow = game.attach(game.create("Round"), "Game.GameFlow", 0, shortRound ? R"({"RoundSeconds":0.2})" : "{}");
            observer = game.attach(game.create("Input"), "UiProbeScripts.MenuObserver", 0);
            settle();
            REQUIRE(runtime.active_screen(ui::GAME_CONTEXT) == named("Title"));
            REQUIRE(app.time().timeScale == 0.0f);
        }

        [[nodiscard]] ui::instance_handle named(std::string_view name) const {
            const auto handle = runtime.find_registered(ui::GAME_CONTEXT, name);
            REQUIRE(handle.is_valid());
            return handle;
        }

        void settle() {
            CONJURE_REQUIRE_OK(app.step_frame(1.0 / 60.0));
            CONJURE_REQUIRE_OK(app.step_frame(1.0 / 60.0));
        }

        void key(menu_key code, menu_edge edge) {
            events.push_event(platform::key_event{.keyCode = code, .action = edge});
        }

        void tap(menu_key code) {
            key(code, menu_edge::PRESS);
            key(code, menu_edge::RELEASE);
            settle();
        }

        void pad(menu_pad button, menu_edge edge) {
            events.push_event(platform::gamepad_button_event{0, button, edge});
        }

        void tap(menu_pad button) {
            pad(button, menu_edge::PRESS);
            pad(button, menu_edge::RELEASE);
            settle();
        }

        void start_round() {
            tap(menu_key::ENTER);
            REQUIRE(runtime.active_screen(ui::GAME_CONTEXT) == named("Round"));
            REQUIRE(app.time().timeScale == 1.0f);
        }

        void check_resume() {
            CHECK_FALSE(runtime.top_modal(ui::GAME_CONTEXT).is_valid());
            CHECK(runtime.active_screen(ui::GAME_CONTEXT) == named("Round"));
            CHECK(app.time().timeScale == 1.0f);
        }
    };
}

TEST_SUITE("bindings/ui_menus") {
    TEST_CASE("menus - clicking Pause on the round HUD opens the same modal as Start [dotnet]" *
              doctest::timeout(120)) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        log_capture logs = {};
        logs.allow_errors();
        menu_session menu = {};
        menu.start_round();
        // The HUD's Pause button spans (16,16) to (196,76) at the reference size.
        const auto size = menu.events.window_size();
        const math::vec2 centre = {106.0f * static_cast<f32>(size.x) / 1920.0f,
                                   46.0f * static_cast<f32>(size.y) / 1080.0f};
        menu.events.push_event(platform::mouse_move_event{centre});
        menu.events.push_event(platform::mouse_button_event{platform::mouse_button::LEFT, menu_edge::PRESS});
        menu.settle();
        CHECK_FALSE(menu.runtime.top_modal(ui::GAME_CONTEXT).is_valid());
        menu.events.push_event(platform::mouse_button_event{platform::mouse_button::LEFT, menu_edge::RELEASE});
        menu.settle();
        CHECK(menu.runtime.top_modal(ui::GAME_CONTEXT) == menu.named("Pause"));
        CHECK(menu.app.time().timeScale == 0.0f);
        menu.tap(menu_key::ENTER);
        menu.check_resume();
    }

    TEST_CASE("menus - held Escape closes only Settings and cannot reopen Pause in gameplay [dotnet]" *
              doctest::timeout(120)) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        log_capture logs = {};
        logs.allow_errors(); // No font in a headless fixture.
        menu_session menu = {};
        menu.start_round();
        menu.key(menu_key::ESCAPE, menu_edge::PRESS);
        menu.settle();
        REQUIRE(menu.runtime.top_modal(ui::GAME_CONTEXT) == menu.named("Pause"));
        REQUIRE(menu.app.time().timeScale == 0.0f);
        CHECK(menu.game.field_i64(menu.observer, "BackPresses") == 1);
        menu.key(menu_key::ESCAPE, menu_edge::RELEASE);
        menu.tap(menu_key::DOWN);
        menu.tap(menu_key::ENTER);
        REQUIRE(menu.runtime.top_modal(ui::GAME_CONTEXT) == menu.named("Settings"));
        menu.key(menu_key::ESCAPE, menu_edge::PRESS);
        menu.settle();
        menu.key(menu_key::ESCAPE, menu_edge::REPEAT);
        menu.settle();
        CHECK(menu.runtime.top_modal(ui::GAME_CONTEXT) == menu.named("Pause"));
        menu.key(menu_key::ESCAPE, menu_edge::RELEASE);
        // The opener still has focus.
        menu.tap(menu_key::ENTER);
        CHECK(menu.runtime.top_modal(ui::GAME_CONTEXT) == menu.named("Settings"));
        menu.tap(menu_key::ESCAPE);
        menu.key(menu_key::ESCAPE, menu_edge::PRESS);
        menu.settle();
        menu.key(menu_key::ESCAPE, menu_edge::REPEAT);
        menu.settle();
        menu.check_resume();
        CHECK(menu.game.field_i64(menu.observer, "BackPresses") == 1);
        menu.key(menu_key::ESCAPE, menu_edge::RELEASE);
        menu.settle();
        menu.check_resume();
    }

    TEST_CASE("menus - held B cannot close both menus or leak to the round [dotnet]" * doctest::timeout(120)) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        log_capture logs = {};
        logs.allow_errors();
        menu_session menu = {};
        menu.start_round();
        menu.tap(menu_pad::START);
        REQUIRE(menu.runtime.top_modal(ui::GAME_CONTEXT) == menu.named("Pause"));
        menu.tap(menu_pad::DPAD_DOWN);
        menu.tap(menu_pad::A);
        REQUIRE(menu.runtime.top_modal(ui::GAME_CONTEXT) == menu.named("Settings"));
        menu.pad(menu_pad::B, menu_edge::PRESS);
        menu.settle();
        menu.pad(menu_pad::B, menu_edge::REPEAT);
        menu.settle();
        CHECK(menu.runtime.top_modal(ui::GAME_CONTEXT) == menu.named("Pause"));
        menu.pad(menu_pad::B, menu_edge::RELEASE);
        menu.pad(menu_pad::B, menu_edge::PRESS);
        menu.settle();
        menu.pad(menu_pad::B, menu_edge::REPEAT);
        menu.settle();
        menu.check_resume();
        menu.pad(menu_pad::B, menu_edge::RELEASE);
        menu.settle();
        menu.check_resume();
        CHECK(menu.game.field_i64(menu.observer, "BackPresses") == 0);
    }

    TEST_CASE("menus - a throwing volume listener leaves Music changed and Back usable [dotnet]" *
              doctest::timeout(120)) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        log_capture logs = {};
        logs.allow_errors();
        menu_session menu = {};
        menu.tap(menu_key::DOWN);
        menu.tap(menu_key::ENTER);
        REQUIRE(menu.runtime.top_modal(ui::GAME_CONTEXT) == menu.named("Settings"));
        menu.tap(menu_key::RIGHT);
        CHECK(menu.game.field_i64(menu.observer, "Throws") == 1);
        CHECK(logs.contains(core::log_level::ERR, "ThrowOnChange"));
        CONJURE_CHECK_APPROX(static_cast<f32>(menu.game.field_f64(menu.flow, "Volume")), 0.65f);
        CONJURE_CHECK_APPROX(static_cast<f32>(menu.game.field_f64(menu.observer, "Previous")), 0.6f);
#if defined(CONJURE_WITH_AUDIO) && CONJURE_WITH_AUDIO
        auto &audioEngine = CONJURE_REQUIRE_NOT_NULL(menu.app.context().audio);
        const auto music = audioEngine.group(audioEngine.find_group(core::string_id::intern("Music")));
        REQUIRE(music.has_value());
        CONJURE_CHECK_APPROX(music->gain, 0.65f);
#endif
        menu.tap(menu_key::ESCAPE);
        CHECK_FALSE(menu.runtime.top_modal(ui::GAME_CONTEXT).is_valid());
        CHECK(menu.runtime.active_screen(ui::GAME_CONTEXT) == menu.named("Title"));
        menu.tap(menu_key::UP);
        menu.start_round();
    }

    TEST_CASE("menus - replacing GameFlow clears stacked menus and resets the round before Resume [dotnet]" *
              doctest::timeout(120)) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        log_capture logs = {};
        logs.allow_errors();
        menu_session menu = {};
        menu.start_round();
        menu.tap(menu_pad::START);
        REQUIRE(menu.runtime.top_modal(ui::GAME_CONTEXT) == menu.named("Pause"));
        menu.tap(menu_pad::DPAD_DOWN);
        menu.tap(menu_pad::A);
        REQUIRE(menu.runtime.top_modal(ui::GAME_CONTEXT) == menu.named("Settings"));

        // Replace the behaviour without tearing down the game's persistent UI registry.
        const auto previous = menu.game.runtime().find_entity_by_name("Round");
        REQUIRE_FALSE(previous.is_null());
        menu.game.runtime().remove_script(previous, menu.flow);
        menu.flow = menu.game.attach(menu.game.create("Next"), "Game.GameFlow", 0, R"({"RoundSeconds":0.2})");
        menu.settle();
        REQUIRE(menu.runtime.active_screen(ui::GAME_CONTEXT) == menu.named("Title"));
        REQUIRE_FALSE(menu.runtime.top_modal(ui::GAME_CONTEXT).is_valid());
        CHECK(menu.app.time().timeScale == 0.0f);

        // Restore a paused round without Begin or Retry, both of which would set the timer themselves.
        CONJURE_REQUIRE_OK(menu.runtime.show_screen(menu.named("Round")));
        CONJURE_REQUIRE_OK(menu.runtime.push_modal(menu.named("Pause")));
        menu.settle();
        menu.tap(menu_key::ENTER);
        menu.settle();
        menu.check_resume();
        for (u32 pair = 0; pair < 7; ++pair) {
            menu.settle();
        }
        CHECK(menu.runtime.active_screen(ui::GAME_CONTEXT) == menu.named("Over"));
        CHECK(menu.app.time().timeScale == 0.0f);
    }

    TEST_CASE("menus - reloading scripts gives a playing round its time again [dotnet]" * doctest::timeout(120)) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        log_capture logs = {};
        logs.allow_errors();
        menu_session menu(true);
        menu.start_round();
        for (u32 pair = 0; pair < 4; ++pair) {
            menu.settle();
        }
        menu.check_resume();
        CONJURE_REQUIRE_OK(menu.game.runtime().reload_game_assembly(bindings_test::test_scripts_assembly()));
        for (u32 pair = 0; pair < 3; ++pair) {
            menu.settle();
        }
        menu.check_resume();
        for (u32 pair = 0; pair < 5; ++pair) {
            menu.settle();
        }
        CHECK(menu.runtime.active_screen(ui::GAME_CONTEXT) == menu.named("Over"));
        CHECK(menu.app.time().timeScale == 0.0f);
    }

    TEST_CASE("menus - the title and slider work without a Music sound group [dotnet]" * doctest::timeout(120)) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        log_capture logs = {};
        logs.allow_errors();
        menu_session menu(false, false);
        menu.tap(menu_key::DOWN);
        menu.tap(menu_key::ENTER);
        REQUIRE(menu.runtime.top_modal(ui::GAME_CONTEXT) == menu.named("Settings"));
        menu.tap(menu_key::RIGHT);
        menu.tap(menu_key::RIGHT);
        CONJURE_CHECK_APPROX(static_cast<f32>(menu.game.field_f64(menu.flow, "Volume")), 0.7f);
#if defined(CONJURE_WITH_AUDIO) && CONJURE_WITH_AUDIO
        u32 warnings = 0;
        for (const auto &message : logs.messages(core::log_level::WARN)) {
            if (message.find("Music sound group") != std::string::npos) {
                ++warnings;
            }
        }
        CHECK(warnings == 1);
#endif
        menu.tap(menu_key::ESCAPE);
        menu.tap(menu_key::UP);
        menu.start_round();
    }

    TEST_CASE("menus - the end of a short round shows Game Over and Retry starts another [dotnet]" *
              doctest::timeout(120)) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        log_capture logs = {};
        logs.allow_errors();
        menu_session menu(true);
        menu.start_round();
        for (u32 pass = 0; pass < 2; ++pass) {
            for (u32 pair = 0; pair < 8; ++pair) {
                menu.settle();
            }
            REQUIRE(menu.runtime.active_screen(ui::GAME_CONTEXT) == menu.named("Over"));
            CHECK(menu.app.time().timeScale == 0.0f);
            menu.tap(menu_pad::A);
            menu.check_resume();
        }
    }
}
