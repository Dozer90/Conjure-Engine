#include "conjure/testing/doctest.h"

#include "conjure/testing/log_capture.h"
#include "conjure/testing/temp_directory.h"
#include "engine_test_support.h"

#include "engine/game_icon.h"
#include "engine/subsystems/platform_subsystem.h"

#include "conjure/core/image.h"
#include "conjure/core/platform_detect.h"
#include "conjure/engine/engine_config.h"
#include "conjure/engine/export.h"
#include "conjure/engine/project.h"
#include "conjure/platform/window.h"

#include <filesystem>
#include <string>
#include <vector>

using namespace conjure;
using namespace conjure::engine;
using namespace conjure::testing;

TEST_SUITE("engine/game_icon") {
    TEST_CASE("game_icon - no choice gives the upright mark at every window size") {
        temp_directory directory("game_icon_default");
        const project game = engine_test::write_project(directory.path(), "Fire");
        std::vector<std::string> warnings = {};
        const auto icons = game_icon::pictures(game, warnings);
        CHECK(warnings.empty());
        CONJURE_REQUIRE_OK(platform::validate_window_icon(icons));
        REQUIRE(icons.size() == 9);
        CHECK(icons.front().width() == 16);
        const auto &mark = icons.back();
        REQUIRE(mark.width() == 256);
        REQUIRE(mark.height() == 256);
        CHECK(mark.pixel(128, 60).a == 255);
        CHECK(mark.pixel(97, 116).a == 0);
        CHECK(mark.pixel(128, 225).a == 255);
        CHECK(mark.pixel(161, 225).a == 0);
        CHECK(mark.pixel(0, 0).a == 0);
    }

    TEST_CASE("game_icon - missing or transparent choice names the picture and uses the mark") {
        log_capture logs = {};
        temp_directory directory("game_icon_missing");
        project game = engine_test::write_project(directory.path(), "Fire");
        game.description().icon = "assets://logo.png";
        SUBCASE("missing") {
            REQUIRE_FALSE(std::filesystem::exists(game.assets_directory() / "logo.png"));
        }
        SUBCASE("unreadable picture") {
            CONJURE_REQUIRE_OK(directory.write_text("assets/logo.png", "not a PNG"));
        }
        SUBCASE("transparent") {
            core::image clear(32, 32);
            clear.fill({255, 255, 255, 0});
            CONJURE_REQUIRE_OK(clear.save_png(game.assets_directory() / "logo.png"));
        }
        std::vector<std::string> warnings = {};
        const auto icons = game_icon::pictures(game, warnings);
        REQUIRE(warnings.size() == 1);
        CHECK(warnings.front().find("assets://logo.png") != std::string::npos);
        CHECK(warnings.front().find("Conjure") != std::string::npos);
        REQUIRE_FALSE(icons.empty());
        CHECK(icons.back().pixel(128, 225).a == 255);
    }

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    TEST_CASE("game_icon - centre square is unmasked with the first square as transparent fallback") {
        temp_directory directory("game_icon_crop");
        project game = engine_test::write_project(directory.path(), "Fire");
        game.description().icon = "assets://logo.png";
        core::image strip(12, 4);
        strip.fill({0, 0, 0, 0});
        const core::rgba8 expected = {25, 70, 120, 255};
        u32 start = 4;
        SUBCASE("a visible centre takes precedence over the first square") {
            strip.fill({255, 0, 0, 255});
        }
        SUBCASE("centre blank") {
            start = 0;
        }
        for (u32 y = 0; y < 4; ++y) {
            for (u32 x = 0; x < 4; ++x) {
                strip.set_pixel(start + x, y, expected);
            }
        }
        CONJURE_REQUIRE_OK(strip.save_png(game.assets_directory() / "logo.png"));
        std::vector<std::string> warnings = {};
        const auto icons = game_icon::pictures(game, warnings);
        REQUIRE(warnings.size() == 1);
        CHECK(warnings.front().find("256") != std::string::npos);
        REQUIRE(icons.size() == 9);
        for (const auto &icon : icons) {
            CHECK(icon.pixel(0, 0) == expected);
            CHECK(icon.pixel(icon.width() - 1, icon.height() - 1) == expected);
        }
    }

    TEST_CASE("game_icon - reduction averages light and never borrows colour from clear pixels") {
        temp_directory directory("game_icon_filter");
        project game = engine_test::write_project(directory.path(), "Fire");
        game.description().icon = "assets://logo.png";
        core::image image(512, 512);
        image.fill({0, 255, 0, 0});
        image.set_pixel(0, 0, {255, 0, 0, 255});
        image.set_pixel(1, 0, {0, 0, 0, 255});
        CONJURE_REQUIRE_OK(image.save_png(game.assets_directory() / "logo.png"));
        std::vector<std::string> warnings = {};
        const auto icons = game_icon::pictures(game, warnings);
        REQUIRE(warnings.empty());
        REQUIRE_FALSE(icons.empty());
        const auto pixel = icons.back().pixel(0, 0);
        CHECK(pixel.r == 188);
        CHECK(pixel.g == 0);
        CHECK(pixel.a == 128);
    }
#endif

#if CONJURE_PLATFORM_WINDOWS || CONJURE_PLATFORM_LINUX
    TEST_CASE("game_icon - cancelled icon copy leaves no partial files to publish") {
        temp_directory directory("game_icon_cancel");
        const project game = engine_test::write_project(directory.path() / "project", "Fire");
        const auto output = directory.path() / "new";
        REQUIRE(std::filesystem::create_directories(output / "cooked"));
        export_report report = {};
        report.runtimeFile = "Fire";
        bool cancelled = false;
        game_icon::stage(game, output, report, [&] {
            cancelled = std::filesystem::exists(directory.path() / "pictures/16.png");
            return !cancelled;
        });
        CHECK(cancelled);
        CHECK(report.copiedFiles.empty());
        CHECK_FALSE(std::filesystem::exists(output / "cooked/icons"));
    }

    TEST_CASE("game_icon - occupied scratch is spared and only warns") {
        temp_directory directory("game_icon_occupied");
        const project game = engine_test::write_project(directory.path() / "project", "Fire");
        const auto output = directory.path() / "new";
        REQUIRE(std::filesystem::create_directories(output / "cooked"));
        CONJURE_REQUIRE_OK(directory.write_text("pictures", "mine"));
        export_report report = {};
        report.runtimeFile = "Fire";
        game_icon::stage(game, output, report, [] { return true; });
        CHECK_FALSE(report.warnings.empty());
        CHECK(report.copiedFiles.empty());
        CHECK(std::filesystem::file_size(directory.path() / "pictures") == 4);
        CHECK_FALSE(std::filesystem::exists(output / "cooked/icons"));
    }
#endif

    TEST_CASE("game_icon - only a cooked interactive player takes the launcher identity") {
        temp_directory directory("game_icon_id");
        project game = engine_test::write_project(directory.path(), "Fire");
        engine_config config = {};
        config.headless = false;
        CHECK(platform_subsystem::make_window_desc(config, &game).applicationId.empty());
        game.description().cooked = true;
        const auto player = platform_subsystem::make_window_desc(config, &game);
        if constexpr (CONJURE_PLATFORM_LINUX != 0 || CONJURE_PLATFORM_WINDOWS != 0) {
            CHECK(player.applicationId == game_icon::launcher_id("Fire"));
            CHECK_FALSE(player.applicationId.empty());
        }
        config.editor = true;
        CHECK(platform_subsystem::make_window_desc(config, &game).applicationId.empty());
        config.editor = false;
        config.headless = true;
        CHECK(platform_subsystem::make_window_desc(config, &game).applicationId.empty());
        CHECK(platform_subsystem::make_window_desc(config).applicationId.empty());
    }
}
