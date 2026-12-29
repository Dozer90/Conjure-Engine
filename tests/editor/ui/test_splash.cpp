#include "conjure/testing/doctest.h"

#include "editor/ui/splash.h"

#include <algorithm>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>

using namespace conjure;
using namespace conjure::editor::ui;

TEST_SUITE("editor/splash") {
    TEST_CASE("splash - report only real work on the current project and cut at a whole character") {
        using engine::startup_stage;
        const auto width = [](std::string_view text) { return static_cast<float>(text.size()); };
        CHECK(splash_label(startup_stage::STARTING, "Garden", 60, width) == "Starting Conjure...");
        CHECK(splash_label(startup_stage::SCANNING, "", 60, width) == "Starting Conjure...");
        CHECK(splash_label(startup_stage::SCANNING, "Garden", 60, width) == "Scanning assets for Garden...");
        CHECK(splash_label(startup_stage::COMPILING, "Garden", 60, width) == "Compiling scripts for Garden...");
        const std::string prefix = "Scanning assets for ";
        const float space = static_cast<float>(prefix.size() + 6);
        const std::string name = "ab\xC3\xA9" "de";
        CHECK(splash_label(startup_stage::SCANNING, name, space, width) == prefix + "ab...");
        CHECK(splash_label(startup_stage::SCANNING, name, space + 1, width) == prefix + "ab\xC3\xA9...");
        CHECK(splash_label(startup_stage::SCANNING, "abcdef", space, width) == prefix + "abc...");
    }

    TEST_CASE("splash - only an X11 session may place a Linux card including when XWayland is installed") {
        CHECK(splash_on_x11("x11", ":0", ""));
        CHECK(splash_on_x11("", ":1", ""));
        CHECK(splash_on_x11("x11", ":1", "wayland-0"));
        CHECK_FALSE(splash_on_x11("wayland", ":0", "wayland-0"));
        CHECK_FALSE(splash_on_x11("wayland", ":0", ""));
        CHECK_FALSE(splash_on_x11("", ":0", "wayland-0"));
        CHECK_FALSE(splash_on_x11("x11", "", ""));
    }

    TEST_CASE("splash - the line moves on its own and returns while the stage stays the same") {
        const auto first = splash_highlight(0);
        const auto middle = splash_highlight(600);
        const auto last = splash_highlight(1200);
        CHECK(first == 0);
        CHECK(middle > first);
        CHECK(middle < last);
        CHECK(last == 251);
        CHECK(splash_highlight(1800) == middle);
        CHECK(splash_highlight(2400) == first);
    }

    TEST_CASE("splash - each follow reaches one paint even without a change of monitor") {
        splash_target target = {};
        splash_screen screen = {100, 200, 1.5f};
        std::string name = {};
        CHECK_FALSE(target.take(screen, name));
        target.follow("Garden", std::nullopt);
        CHECK(target.take(screen, name));
        CHECK(name == "Garden");
        CHECK(screen.x == 100);
        CHECK_FALSE(target.take(screen, name));
        target.follow("Garden", screen);
        CHECK(target.take(screen, name));
        CHECK_FALSE(target.take(screen, name));
        // If both notifications arrive before paint, keep the latest name and the last known screen.
        target.follow("Garden", splash_screen{300, 400, 2.0f});
        target.follow("Orchard", std::nullopt);
        CHECK(target.take(screen, name));
        CHECK(name == "Orchard");
        CHECK(screen.x == 300);
        CHECK(screen.y == 400);
        CHECK(screen.scale == 2.0f);
        CHECK_FALSE(target.take(screen, name));
    }

    TEST_CASE("splash - the bundled card scales as a whole and changes the line without clearing the name") {
        splash_picture picture = {};
        float scale = 1.0f;
        SUBCASE("100 percent") {}
        SUBCASE("150 percent") { scale = 1.5f; }
        REQUIRE(picture.prepare(scale));
        const auto &frame = picture.draw(engine::startup_stage::SCANNING, "Garden", 0);
        CHECK(frame.width == static_cast<int>(392.0f * scale));
        CHECK(frame.height == static_cast<int>(150.0f * scale));
        const auto before = frame.pixels;
        const auto &later = picture.draw(engine::startup_stage::SCANNING, "Garden", 1200);
        REQUIRE(later.pixels != before);
        const auto count = static_cast<usize>(frame.width) * static_cast<usize>(120.0f * scale);
        CHECK(std::equal(before.begin(), before.begin() + static_cast<std::ptrdiff_t>(count), later.pixels.begin()));
        const auto &next = picture.draw(engine::startup_stage::COMPILING, "Garden", 1200);
        CHECK_FALSE(std::equal(
          before.begin(), before.begin() + static_cast<std::ptrdiff_t>(count), next.pixels.begin()
        ));
    }

    TEST_CASE("splash - the scaled rounded edge survives a change of stage and project") {
        splash_picture picture = {};
        float scale = 1.0f;
        int edge = 1;
        int corner = 2;
        SUBCASE("100 percent") {}
        SUBCASE("150 percent") {
            scale = 1.5f;
            edge = 2;
            corner = 3;
        }
        REQUIRE(picture.prepare(scale));
        const auto checkEdge = [edge, corner](const splash_frame &frame) {
            const auto pixel = [&frame](int x, int y) {
                return frame.pixels[static_cast<usize>(y * frame.width + x)];
            };
            const int right = frame.width - 1;
            const int bottom = frame.height - 1;
            for (int i = 0; i < edge; ++i) {
                CHECK(pixel(20, i) == 0x121418u);
                CHECK(pixel(20, bottom - i) == 0x121418u);
                CHECK(pixel(i, bottom - 20) == 0x121418u);
                CHECK(pixel(right - i, bottom - 20) == 0x121418u);
            }
            CHECK(pixel(20, edge) == 0x1d2026u);
            CHECK(pixel(20, bottom - edge) == 0x1d2026u);
            CHECK(pixel(edge, bottom - 20) == 0x1d2026u);
            CHECK(pixel(right - edge, bottom - 20) == 0x1d2026u);
            // Just inside the rounded window, where a square inner fill would cover the edge.
            CHECK(pixel(corner, edge) == 0x121418u);
            CHECK(pixel(right - corner, bottom - edge) == 0x121418u);
        };
        checkEdge(picture.draw(engine::startup_stage::STARTING, "", 0));
        checkEdge(picture.draw(engine::startup_stage::SCANNING, "Garden", 600));
        checkEdge(picture.draw(engine::startup_stage::COMPILING, "Orchard", 1200));
    }
}
