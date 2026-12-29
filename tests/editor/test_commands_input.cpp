#include "conjure/testing/doctest.h"

#include "conjure/testing/test_environment.h"

#include "editor_test_support.h"

#include "game_ui/hud_test_support.h"

#include "conjure/core/json/document.h"
#include "conjure/core/math.h"
#include "conjure/editor/editor_context.h"
#include "conjure/editor/protocol/protocol_message.h"
#include "conjure/engine/application.h"
#include "conjure/engine/engine_context.h"
#include "conjure/platform/event.h"
#include "conjure/platform/gamepad.h"
#include "conjure/platform/input.h"
#include "conjure/platform/input_state.h"
#include "conjure/platform/key.h"
#include "conjure/platform/mouse_button.h"
#include "conjure/platform/null_backend.h"
#include "conjure/platform/window.h"
#include "conjure/scene/scene.h"
#include "conjure/ui/handles.h"
#include "conjure/ui/ui_runtime.h"

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    #include "conjure/scripting/script_runtime.h"
#endif

#include <filesystem>
#include <span>
#include <string>
#include <vector>

// input.* (docs/design/04_editor.md 4.4, 7): synthetic input over the null platform backend. The null window
// publishes the input state at the start of every frame, before the editor's frame tasks tick, so a case pumps
// one frame after an inject to read its effect through platform::input::snapshot().

using namespace conjure;
using namespace conjure::editor;

namespace {
    editor_test::headless_editor_options input_menu_options() {
        editor_test::headless_editor_options options = {};
        options.extraProjectJson = std::string(editor_test::HUD_PROJECT_JSON);
        return options;
    }

    // Only the middle quarter of the surface is a button. Its sole route raises one occurrence per click.
    ui::ui_runtime &show_input_menu(editor_test::headless_editor &editor) {
        editor_test::add_hud(editor, R"({
          "format":"conjure.ui","version":1,"kind":"SCREEN","navigation":"CAPTURE","defaultFocus":2,
          "nextNodeId":3,"nextMemberId":2,"contract":{"name":"TapMenu","events":[{"id":1,"name":"Clicked"}]},
          "root":{"id":1,"type":"panel","children":[{"id":2,"type":"button",
            "layout":{"x":{"anchor":[0.25,0.75]},"y":{"anchor":[0.25,0.75]}}}]},
          "routes":[{"node":2,"on":"clicked","do":[{"do":"emit","event":"Clicked"}]}]
        })");
        (void) editor.ok("play.start");
        editor_test::show_hud(editor);
        editor.pump(2);
        ui::ui_runtime &runtime = CONJURE_REQUIRE_NOT_NULL(editor.context().engine_context().ui);
        REQUIRE(runtime.active_screen(ui::GAME_CONTEXT).is_valid());
        return runtime;
    }

    const platform::input_state &published(editor_test::headless_editor &editor) {
        platform::input *input = editor.context().input();
        REQUIRE(input != nullptr);
        return input->snapshot();
    }

    std::vector<u32> published_text(editor_test::headless_editor &editor) {
        const std::span<const u32> text = published(editor).text();
        return std::vector<u32>(text.begin(), text.end());
    }
}

TEST_SUITE("editor/commands_input") {

    TEST_CASE("input.inject - a tap on the middle of a game button clicks only the menu") {
        editor_test::headless_editor editor(input_menu_options());
        ui::ui_runtime &runtime = show_input_menu(editor);
        const u64 before = runtime.counters().occurrencesQueued;
        const math::uvec2 size = editor.context().engine_context().window->window_size();
        const math::vec2 centre = math::vec2(size) * 0.5f;
        (void) editor.ok("input.inject", core::json::object({
          {"position", core::json::array({centre.x, centre.y})},
          {"button", "LEFT"},
        }));
        CHECK(runtime.counters().occurrencesQueued == before);
        editor.pump(1);
        CHECK_FALSE(published(editor).is_mouse_button_pressed(platform::mouse_button::LEFT));
        CHECK_FALSE(published(editor).is_mouse_button_down(platform::mouse_button::LEFT));
        CHECK(published(editor).mousePosition == centre);
        CHECK(runtime.counters().occurrencesQueued == before);
        editor.pump(2);
        CHECK(runtime.counters().occurrencesQueued == before + 1);
        CHECK_FALSE(published(editor).is_mouse_button_down(platform::mouse_button::LEFT));
        (void) editor.ok("play.stop");
    }

    TEST_CASE("input.inject - Enter and gamepad confirm activate focus while paused and stepped") {
        editor_test::headless_editor editor(input_menu_options());
        ui::ui_runtime &runtime = show_input_menu(editor);
        const u64 before = runtime.counters().occurrencesQueued;
        (void) editor.ok("play.pause");
        (void) editor.ok("input.inject", core::json::object({{"key", "ENTER"}}));
        editor.pump(1);
        CHECK_FALSE(published(editor).is_key_pressed(platform::key::ENTER));
        editor.pump(2);
        CHECK(runtime.counters().occurrencesQueued == before + 1);

        (void) editor.ok("input.inject", core::json::object({{"gamepadButton", "A"}, {"action", "press"}}));
        (void) editor.ok("play.step", core::json::object({{"fixedSteps", 1}}));
        CHECK_FALSE(published(editor).gamepad(0).is_down(platform::gamepad_button::A));
        (void) editor.ok("input.inject", core::json::object({{"gamepadButton", "A"}, {"action", "release"}}));
        (void) editor.ok("play.step", core::json::object({{"fixedSteps", 1}}));
        CHECK(runtime.counters().occurrencesQueued == before + 2);
        (void) editor.ok("play.stop");
    }

    TEST_CASE("input.inject - a pointer tap uses the last sent position across real mouse moves") {
        editor_test::headless_editor editor(input_menu_options());
        ui::ui_runtime &runtime = show_input_menu(editor);
        const u64 before = runtime.counters().occurrencesQueued;
        auto &window = CONJURE_REQUIRE_NOT_NULL(editor.context().engine_context().window->as_null());
        const math::vec2 centre = math::vec2(window.window_size()) * 0.5f;
        // Before any position was sent, a tap cannot borrow the physical pointer over the button.
        window.push_event(platform::mouse_move_event{.position = centre});
        (void) editor.ok("input.inject", core::json::object({{"button", "LEFT"}}));
        editor.pump(1);
        CHECK(published(editor).is_mouse_button_down(platform::mouse_button::LEFT));
        editor.pump(2);
        CHECK(runtime.counters().occurrencesQueued == before);

        (void) editor.ok("input.inject", core::json::object({{"position", core::json::array({centre.x, centre.y})}}));
        editor.pump(1);
        window.push_event(platform::mouse_move_event{.position = math::vec2(1.0f)});
        (void) editor.ok("input.inject", core::json::object({{"button", "LEFT"}}));
        editor.pump(1);
        CHECK(published(editor).mousePosition == centre);
        CHECK_FALSE(published(editor).is_mouse_button_down(platform::mouse_button::LEFT));
        window.push_event(platform::mouse_move_event{.position = math::vec2(2.0f)});
        editor.pump(1);
        window.push_event(platform::cursor_enter_event{.entered = false});
        editor.pump(1);
        CHECK(runtime.counters().occurrencesQueued == before + 1);
        (void) editor.ok("play.stop");
    }

    TEST_CASE("input.inject - closing a menu before release leaves no held button or stale click") {
        editor_test::headless_editor editor(input_menu_options());
        ui::ui_runtime &runtime = show_input_menu(editor);
        const u64 before = runtime.counters().occurrencesQueued;
        (void) editor.ok("input.inject", core::json::object({{"key", "SPACE"}, {"holdFrames", 3}}));
        editor.pump(1);
        CHECK_FALSE(published(editor).is_key_down(platform::key::SPACE));
        CONJURE_REQUIRE_OK(runtime.hide(runtime.active_screen(ui::GAME_CONTEXT)));
        editor.pump(4);
        CHECK_FALSE(published(editor).is_key_down(platform::key::SPACE));
        CHECK(runtime.counters().occurrencesQueued == before);
        editor_test::show_hud(editor);
        editor.pump(2);
        (void) editor.ok("input.inject", core::json::object({{"key", "SPACE"}}));
        editor.pump(3);
        CHECK(runtime.counters().occurrencesQueued == before + 1);
        (void) editor.ok("play.stop");
    }

    TEST_CASE("input.clear - disarms the game button and discards queued presses and old tap releases") {
        editor_test::headless_editor editor(input_menu_options());
        ui::ui_runtime &runtime = show_input_menu(editor);
        const u64 before = runtime.counters().occurrencesQueued;
        const math::vec2 centre = math::vec2(editor.context().engine_context().window->window_size()) * 0.5f;
        (void) editor.ok("input.inject", core::json::object({
          {"position", core::json::array({centre.x, centre.y})}, {"button", "LEFT"}, {"holdFrames", 5},
        }));
        editor.pump(1);
        (void) editor.ok("input.inject", core::json::object({{"text", "discard this"}}));
        (void) editor.ok("input.clear");
        (void) editor.ok("input.inject", core::json::object({
          {"position", core::json::array({centre.x, centre.y})}, {"button", "LEFT"}, {"action", "release"},
        }));
        editor.pump(1);
        CHECK(published_text(editor).empty());
        CHECK(runtime.counters().occurrencesQueued == before);

        // The old tap must not release the next press on the same button.
        (void) editor.ok("input.inject", core::json::object({{"button", "LEFT"}, {"action", "press"}}));
        editor.pump(6);
        CHECK(runtime.counters().occurrencesQueued == before);
        (void) editor.ok("input.inject", core::json::object({{"button", "LEFT"}, {"action", "release"}}));
        editor.pump(1);
        CHECK(runtime.counters().occurrencesQueued == before + 1);
        (void) editor.ok("play.stop");
    }

    TEST_CASE("input.inject - Stop drops pending input and a delayed release cannot reach the next Play") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("play.start");
        (void) editor.ok("input.inject", core::json::object({{"key", "SPACE"}, {"holdFrames", 4}}));
        editor.pump(1);
        REQUIRE(published(editor).is_key_down(platform::key::SPACE));
        (void) editor.ok("input.inject", core::json::object({{"key", "Q"}}));
        (void) editor.ok("play.stop");
        (void) editor.ok("play.start");
        editor.pump(1);
        CHECK_FALSE(published(editor).is_key_down(platform::key::SPACE));
        CHECK_FALSE(published(editor).is_key_pressed(platform::key::Q));
        (void) editor.ok("input.inject", core::json::object({{"key", "SPACE"}, {"action", "press"}}));
        editor.pump(5);
        CHECK(published(editor).is_key_down(platform::key::SPACE));
        (void) editor.ok("play.stop");
    }

    TEST_CASE("input.inject - project switch cancels a tap waiting for release") {
        editor_test::headless_editor editor = {};
        const auto other = editor.project_directory() / "second";
        (void) editor.ok("project.create", core::json::object({{"path", other.generic_string()}, {"name", "Second"}}));
        (void) editor.ok("input.inject", core::json::object({{"key", "SPACE"}, {"holdFrames", 6}}));
        editor.pump(1);
        REQUIRE(published(editor).is_key_down(platform::key::SPACE));
        REQUIRE(editor.context().frame_task_count() == 1);
        (void) editor.ok("project.open", core::json::object({{"path", other.generic_string()}, {"discard", true}}));
        editor.pump(1);
        REQUIRE(editor.ok("project.info").root()["name"].as_string() == "Second");
        CHECK(editor.context().frame_task_count() == 0);
        (void) editor.ok("input.inject", core::json::object({{"key", "SPACE"}, {"action", "press"}}));
        editor.pump(7);
        CHECK(published(editor).is_key_down(platform::key::SPACE));
    }

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    TEST_CASE("input.inject - a script sees an unclaimed tap at the next update and forced step [dotnet]"
      * doctest::timeout(120)) {
        CONJURE_TEST_REQUIRE(testing::precondition::DOTNET_RUNTIME);
        editor_test::headless_editor editor(editor_test::dotnet_test_scripts_options());
        auto &runtime = CONJURE_REQUIRE_NOT_NULL(editor.context().scripting());
        const std::string guid = editor.create_entity("Reader");
        (void) editor.ok("script.attach", core::json::object({
          {"entity", guid}, {"className", "Conjure.TestScripts.FrameProbe"},
        }));
        editor.pump(1);
        (void) editor.ok("play.start");
        editor.pump(1);
        const auto scripts = runtime.scripts_of(editor.scene().find_path("Reader"));
        REQUIRE(scripts.size() == 1);
        const auto check = [&](i64 down, u64 frame) {
            const auto fields = runtime.collect_entry_fields(scripts.front());
            CONJURE_REQUIRE_OK(fields);
            CHECK(fields.value().root()["SpaceDown"].as_i64(-1) == down);
            CHECK(fields.value().root()["LastFrame"].as_u64() == frame);
        };
        (void) editor.ok("input.inject", core::json::object({{"key", "SPACE"}}));
        editor.pump(1);
        check(1, editor.context().frame_index());
        editor.pump(2);
        check(0, editor.context().frame_index());
        (void) editor.ok("play.pause");
        (void) editor.ok("input.inject", core::json::object({{"key", "SPACE"}}));
        // The next frame runs the step. Its reply can take one frame more.
        const u64 paused = editor.context().frame_index();
        (void) editor.ok("play.step", core::json::object({{"fixedSteps", 1}}));
        check(1, paused + 1);
        (void) editor.ok("play.stop");
    }
#endif

    TEST_CASE("regression - input.inject text decodes UTF-8 into one text event per code point") {
        editor_test::headless_editor editor = {};
        // "héllo" (5 code points, 6 bytes) and a CJK pair (2 code points, 6 bytes). Each publish clears the
        // pending text, so a frame is pumped after every inject.
        const core::json::document latin = editor.ok("input.inject", core::json::object({{"text", "h\xC3\xA9llo"}}));
        CHECK(latin.root()["injected"].as_i64() == 5);
        editor.pump(1);
        CHECK(published_text(editor) == std::vector<u32>{0x68, 0xE9, 0x6C, 0x6C, 0x6F});
        const core::json::document cjk = editor.ok(
          "input.inject",
          core::json::object({{"text", "\xE6\x97\xA5\xE6\x9C\xAC"}})
        );
        CHECK(cjk.root()["injected"].as_i64() == 2);
        editor.pump(1);
        CHECK(published_text(editor) == std::vector<u32>{0x65E5, 0x672C});
        // ASCII is unchanged, and malformed UTF-8 is refused rather than injected byte by byte.
        CHECK(editor.ok("input.inject", core::json::object({{"text", "abc"}})).root()["injected"].as_i64() == 3);
        CHECK(editor.fail(
          "input.inject",
          core::json::object({{"text", std::string("a\xFF\xFEz")}})
        ) == protocol_error_code::INVALID_ARGS);
        CHECK(editor.fail(
          "input.inject",
          core::json::object({{"text", std::string("truncated \xE6\x97")}})
        ) == protocol_error_code::INVALID_ARGS);
    }

    TEST_CASE("input.inject - a tap presses now and releases after holdFrames through a frame task") {
        editor_test::headless_editor editor = {};
        const core::json::document tapped = editor.ok(
          "input.inject",
          core::json::object({{"key", "Space"}, {"holdFrames", 2}})
        );
        CHECK(tapped.root()["releasePending"].as_bool());
        CHECK(editor.context().frame_task_count() == 1);
        editor.pump(1);
        CHECK(published(editor).is_key_down(platform::key::SPACE));
        editor.pump(3);
        CHECK(editor.context().frame_task_count() == 0);
        // pump(3) ran the release tick and the frame that publishes it.
        CHECK_FALSE(published(editor).is_key_down(platform::key::SPACE));
        CHECK(editor.fail("input.inject") == protocol_error_code::INVALID_ARGS);
        (void) editor.ok("input.clear");
    }

    TEST_CASE("regression - a tap of a key and a mouse button releases both after holdFrames") {
        editor_test::headless_editor editor = {};
        const core::json::document tapped = editor.ok(
          "input.inject",
          core::json::object({{"key", "Space"}, {"button", "Left"}, {"holdFrames", 1}})
        );
        CHECK(tapped.root()["injected"].as_i64() == 2);
        CHECK(tapped.root()["releasePending"].as_bool());
        CHECK(editor.context().frame_task_count() == 1);
        editor.pump(1);
        CHECK(published(editor).is_key_down(platform::key::SPACE));
        CHECK(published(editor).is_mouse_button_down(platform::mouse_button::LEFT));
        editor.pump(2);
        CHECK(editor.context().frame_task_count() == 0);
        CHECK_FALSE(published(editor).is_key_down(platform::key::SPACE));
        CHECK_FALSE(published(editor).is_mouse_button_down(platform::mouse_button::LEFT));
    }

    TEST_CASE("regression - input.inject with an invalid later argument injects nothing") {
        editor_test::headless_editor editor = {};
        CHECK(editor.fail(
          "input.inject",
          core::json::object({{"key", "Space"}, {"button", "NoSuchButton"}, {"action", "press"}})
        ) == protocol_error_code::INVALID_ARGS);
        CHECK(editor.fail(
          "input.inject",
          core::json::object({{"key", "Space"}, {"text", std::string("ok\xFF")}, {"action", "press"}})
        ) == protocol_error_code::INVALID_ARGS);
        CHECK(editor.fail(
          "input.inject",
          core::json::object({{"text", "typed"}, {"key", "Space"}, {"axis", "NoSuchAxis"}})
        ) == protocol_error_code::INVALID_ARGS);
        CHECK(editor.context().frame_task_count() == 0);
        editor.pump(1);
        CHECK_FALSE(published(editor).is_key_down(platform::key::SPACE));
        CHECK(published_text(editor).empty());
    }
}
