#include "conjure/testing/doctest.h"
#include "conjure/testing/headless_engine.h"
#include "conjure/testing/input_script.h"
#include "conjure/testing/sample_project.h"
#include "conjure/testing/soft_raster.h"
#include "conjure/testing/temp_directory.h"
#include "conjure/testing/test_environment.h"

#include "conjure/bindings/bindings_subsystem.h"
#include "conjure/core/image.h"
#include "conjure/core/json/document.h"
#include "conjure/core/types.h"
#include "conjure/engine/application.h"
#include "conjure/engine/engine_context.h"
#include "conjure/engine/engine_time.h"
#include "conjure/engine/project.h"
#include "conjure/modules/module_manager.h"
#include "conjure/modules/module_registry.h"
#include "conjure/platform/button_action.h"
#include "conjure/platform/gamepad.h"
#include "conjure/platform/key.h"
#include "conjure/platform/mouse_button.h"
#include "conjure/scene/components.h"
#include "conjure/scripting/script_runtime.h"
#include "conjure/ui/ui_runtime.h"

#include <array>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <memory>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

using namespace conjure;
using namespace conjure::testing;

namespace {

    using platform::gamepad_button;
    using platform::key;

    // The editor compiles a game's scripts on demand. Point only the staged copy at the assembly CMake built.
    [[nodiscard]] std::filesystem::path stage(const temp_directory &scratch) {
        sample_stage_options options = {};
        options.sampleDirectory = CONJURE_GRID_SWEEPER_DIR;
        options.destination = scratch.file("project");
        options.gameAssembly = CONJURE_GRID_SWEEPER_ASSEMBLY;
        const auto directory = stage_sample_project(options);
        CONJURE_REQUIRE_OK(directory);
        auto project = engine::project::load(directory.value());
        CONJURE_REQUIRE_OK(project);
        project.value().description().scripting.gameAssembly = "managed/Game.dll";
        CONJURE_REQUIRE_OK(project.value().save());
        return directory.value();
    }

    [[nodiscard]] headless_engine_options flight_options(const std::filesystem::path &project, u32 workers) {
        headless_engine_options options = {};
        options.projectDirectory = &project;
        options.jobThreadCount = workers;
        options.enableScripting = true;
        options.addSubsystems = [](engine::application &app) {
            app.add_subsystem(std::make_unique<bindings::scripting_bindings_subsystem>());
        };
        return options;
    }

    void expect_ui(const headless_engine &game, std::string_view screen, std::string_view modal = {}) {
        const auto &runtime = CONJURE_REQUIRE_NOT_NULL(game.context().ui);
        const auto active = runtime.active_screen(ui::GAME_CONTEXT);
        REQUIRE(active.is_valid());
        REQUIRE(active == runtime.find_registered(ui::GAME_CONTEXT, screen));
        const auto top = runtime.top_modal(ui::GAME_CONTEXT);
        REQUIRE(top.is_valid() == !modal.empty());
        if (!modal.empty()) {
            REQUIRE(top == runtime.find_registered(ui::GAME_CONTEXT, modal));
        }
    }

    void expect_drone(const headless_engine &game, f32 x, f32 y) {
        const auto drone = game.find_entity("Drone");
        const auto &pose = CONJURE_REQUIRE_NOT_NULL(game.world().get<scene::local_transform>(drone));
        REQUIRE(std::abs(pose.position.x - x) < 0.0001f);
        REQUIRE(std::abs(pose.position.y - y) < 0.0001f);
    }

    // Compare the HUD's solid shapes at both reference sizes. Glyphs and the two atlas icons are separate draws.
    void check_hud(const headless_engine &game, u32 width, u32 height) {
        const auto &runtime = CONJURE_REQUIRE_NOT_NULL(game.context().ui);
        const auto paint = runtime.paint_surface(
          ui::GAME_CONTEXT, {{0.0f, 0.0f}, {static_cast<f32>(width), static_cast<f32>(height)}}
        );
        REQUIRE(paint.has_value());
        raster_draw_list list = {};
        for (const auto &vertex : paint->data.vertices) {
            list.vertices.push_back({vertex.position.x, vertex.position.y, vertex.uv.x, vertex.uv.y, vertex.colour});
        }
        list.indices = paint->data.indices;
        for (const auto &draw : paint->data.commands) {
            if (draw.material == ui::draw_material::SOLID) {
                list.commands.push_back({
                  .clip = {draw.clip.min.x, draw.clip.min.y, draw.clip.max.x, draw.clip.max.y},
                  .firstIndex = draw.firstIndex,
                  .indexCount = draw.indexCount,
                  .material = raster_material::SOLID
                });
            }
        }

        soft_raster raster(width, height);
        constexpr core::rgba8 CLEAR = {0, 0, 0, 0};
        raster.clear(CLEAR);
        const raster_stats stats = raster.draw(list);
        REQUIRE(stats.rejectedCommands == 0);
        REQUIRE(stats.outOfRangeTriangles == 0);
        const auto image = raster.to_image();
        const u32 top = height * 64 / 720;
        const u32 bottom = height * 648 / 720;
        const core::rgba8 band = image.pixel(0, 0);
        REQUIRE(band.a == 255);
        CHECK(image.pixel(width - 1, top - 1) == band);
        CHECK(image.pixel(0, top) == CLEAR);
        CHECK(image.pixel(width / 2, height / 2) == CLEAR);
        CHECK(image.pixel(0, bottom - 1) == CLEAR);
        CHECK(image.pixel(width - 1, bottom) == band);
        CHECK(image.pixel(1190 * width / 1280, 32 * height / 720) != band);
        CHECK(image.pixel(1158 * width / 1280, 684 * height / 720) != band);
    }

    // The script fields that drive the HUD are private. A matching world hash would not prove these transitions.
    void check_flight_records(const headless_engine &game) {
        struct expected {
            std::string_view name;
            std::string_view detail;
        };
        constexpr std::array<expected, 8> FLIGHT = {{
          {"flight.reset", "Relay A6 16 0"},
          {"flight.loss", "Relay A6 0 0"},
          {"flight.reset", "Relay A6 16 0"},
          {"flight.clues", "Relay B6 12 0 1 of the squares beside you is broken: C6."},
          {"flight.pickup", "Relay C5 10 1"},
          {"flight.clues", "Relay D5 6 1 2 of the squares beside you are broken: D4 and D6."},
          {"flight.pickup", "Relay E3 3 2"},
          {"flight.win", "Relay F1 0 2 Both relics aboard, no charge to spare."}
        }};
        const auto records = game.checks().records();
        REQUIRE(records.size() == FLIGHT.size());
        for (usize index = 0; index < FLIGHT.size(); ++index) {
            CAPTURE(index);
            REQUIRE(records[index].name == FLIGHT[index].name);
            REQUIRE(records[index].detail == FLIGHT[index].detail);
            REQUIRE(records[index].passed);
        }
        REQUIRE(game.checks().all_passed());
    }

    struct run_result {
        u64 hash = 0;
        bool plugins = false;
    };

    [[nodiscard]] run_result replay(u32 workers) {
        const temp_directory scratch("grid_sweeper");
        const auto project = stage(scratch);
        headless_engine game(flight_options(project, workers));
        REQUIRE(game.renderer_enabled());
        REQUIRE(CONJURE_REQUIRE_NOT_NULL(game.context().scripting).is_assembly_loaded());
        auto &input = game.input();
        input.tap_key(10, key::ENTER);
        for (u64 frame = 20; frame <= 170; frame += 10) {
            input.tap_key(frame, frame % 20 == 0 ? key::RIGHT : key::LEFT);
        }
        input.tap_key(200, key::ENTER);
        constexpr std::array ROUTE = {
          key::RIGHT, key::SPACE, key::UP, key::RIGHT, key::RIGHT, key::SPACE,
          key::RIGHT, key::UP, key::UP, key::RIGHT, key::UP, key::UP
        };
        u64 next = 240;
        for (const auto action : ROUTE) {
            input.tap_key(next, action);
            next += 20;
        }
        game.step_frames(180);
        expect_ui(game, "Hud", "Lose");
        expect_drone(game, -2.45f, -2.575f);
        game.step_frames(40);
        expect_ui(game, "Hud");
        game.step_frames(30);
        expect_drone(game, -1.45f, -2.575f);
        check_hud(game, 1280, 720);
        check_hud(game, 1920, 1080);
        game.step_frames(350);
        REQUIRE(game.frame_index() == 600);
        REQUIRE(game.fixed_update_count() == 600);
        REQUIRE_FALSE(game.application().is_quit_requested());
        REQUIRE(game.application().current_exit_code() == engine::exit_code::OK);
        expect_ui(game, "Hud", "Win");
        expect_drone(game, 2.55f, 2.425f);
        check_flight_records(game);

        const auto &registry = CONJURE_REQUIRE_NOT_NULL(game.context().modules).registry();
        bool plugins = false;
        for (const auto id : registry.load_order()) {
            plugins = plugins || !registry.binary_path(id).empty();
        }
        return {game.world_hash(), plugins};
    }

    void compare_record(run_result result) {
        const auto path = std::filesystem::path(CONJURE_GRID_SWEEPER_DIR) / "tests/recorded_hashes.json";
        auto records = core::json::document::object();
        std::error_code error = {};
        if (std::filesystem::exists(path, error)) {
            auto loaded = core::json::document::parse_file(path);
            CONJURE_REQUIRE_OK(loaded);
            records = std::move(loaded).value();
            REQUIRE(records.root().is_object());
        }
        REQUIRE_FALSE(error);
        const std::string_view mode = result.plugins ? "plugin" : "static";
        const auto actual = std::format("{:016x}", result.hash);
        const char *record = std::getenv("CONJURE_RECORD_HASHES");
        if (record != nullptr && std::string_view(record) == "1") {
            records.set(mode, std::string_view(actual));
            CONJURE_REQUIRE_OK(records.write_file(path, true));
            FAIL("Review the new " << mode << " Grid Sweeper hash " << actual << " before committing it.");
        }
        CAPTURE(mode);
        REQUIRE_MESSAGE(records.root()[mode].is_string(), "Missing Grid Sweeper hash. Review " << actual << ".");
        REQUIRE(records.root()[mode].as_string("") == actual);
    }
}

TEST_SUITE("samples/grid_sweeper") {
    TEST_CASE("grid_sweeper - lose, retry and dock on the last charge in 600 fixed steps [dotnet]") {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        const auto first = replay(0);
        for (const u32 workers : {0u, 2u}) {
            CAPTURE(workers);
            const auto again = replay(workers);
            REQUIRE(again.plugins == first.plugins);
            REQUIRE(again.hash == first.hash);
        }
        compare_record(first);
    }

    TEST_CASE("grid_sweeper - the safe detour around B6 saves one charge [dotnet]") {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        const temp_directory scratch("grid_detour");
        const auto project = stage(scratch);
        headless_engine game(flight_options(project, 0));
        constexpr std::array ACTIONS = {
          key::ENTER, key::RIGHT, key::LEFT, key::UP, key::RIGHT, key::RIGHT, key::RIGHT,
          key::SPACE, key::RIGHT, key::UP, key::UP, key::RIGHT, key::UP, key::UP
        };
        u64 next = 10;
        for (const auto action : ACTIONS) {
            game.input().tap_key(next, action);
            next += 10;
        }
        game.step_frames(160);
        expect_ui(game, "Hud", "Win");
        expect_drone(game, 2.55f, 2.425f);
        const auto records = game.checks().records();
        REQUIRE_FALSE(records.empty());
        CHECK(records.back().name == "flight.win");
        CHECK(records.back().detail == "Relay F1 1 2 Both relics aboard, 1 charge to spare.");
        CHECK(game.checks().all_passed());
    }

    TEST_CASE("grid_sweeper - mouse edges, pause and gamepad focus on returning from Settings [dotnet]") {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        const temp_directory scratch("grid_controls");
        const auto project = stage(scratch);
        headless_engine game(flight_options(project, 0));
        auto &input = game.input();
        input.gamepad_connection(2, 0, true);
        input.gamepad_button(10, 0, gamepad_button::A);
        input.mouse_move(20, 1190.0f, 32.0f);
        input.mouse_button(21, platform::mouse_button::LEFT, platform::button_action::PRESS);
        input.mouse_button(26, platform::mouse_button::LEFT, platform::button_action::RELEASE);
        input.gamepad_button(32, 0, gamepad_button::DPAD_DOWN);
        input.gamepad_button(36, 0, gamepad_button::DPAD_DOWN);
        input.gamepad_button(40, 0, gamepad_button::A);
        input.tap_key(45, key::RIGHT);
        input.gamepad_button(50, 0, gamepad_button::B);
        input.gamepad_button(55, 0, gamepad_button::A);
        input.tap_key(60, key::ESCAPE);
        input.tap_key(65, key::ESCAPE);
        input.tap_key(75, key::RIGHT);
        game.step_frames(25);
        expect_ui(game, "Hud");
        game.step_frames(5);
        expect_ui(game, "Hud", "Pause");
        REQUIRE(game.application().time().timeScale == 0.0f);
        game.step_frames(18);
        expect_ui(game, "Hud", "Settings");
        expect_drone(game, -2.45f, -2.575f);
        game.step_frames(5);
        expect_ui(game, "Hud", "Pause");
        game.step_frames(5);
        expect_ui(game, "Hud", "Settings");
        game.step_frames(11);
        expect_ui(game, "Hud");
        REQUIRE(game.application().time().timeScale == 1.0f);
        expect_drone(game, -2.45f, -2.575f);
        game.step_frames(12);
        expect_drone(game, -1.45f, -2.575f);
    }
}
