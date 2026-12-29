#include "conjure/testing/doctest.h"

#include "conjure/testing/log_capture.h"

#include "editor/core/opening.h"

#include "conjure/core/log.h"

#include <memory>
#include <string>
#include <string_view>
#include <utility>

using namespace conjure;
using namespace conjure::editor;

namespace {
    struct fake_startup_window final : startup_window {
        std::shared_ptr<engine::startup_activity> activity = {};
        std::string name = {};
        int opened = 0;
        int closed = 0;

        void open(std::shared_ptr<engine::startup_activity> current, const platform::window *) override {
            ++opened;
            activity = std::move(current);
        }

        void follow(std::string_view project, const platform::window *) override {
            name = project;
        }

        void close() override {
            ++closed;
        }
    };
}

TEST_SUITE("editor/opening") {
    TEST_CASE("opening - only interactive launches show a card including the implicit server") {
        editor_options options = {};
        SUBCASE("headless") { options.headless = true; }
        SUBCASE("exec") { options.execFile = "commands.json"; }
        SUBCASE("export") { options.exportDirectory = "game"; }
        SUBCASE("stdio") { options.aiStdio = true; }
        SUBCASE("server") { options.aiPort = u16{1}; }
        SUBCASE("explicit zero") { options.aiPort = u16{0}; }
        SUBCASE("credential") { options.aiToken = "control"; }
        SUBCASE("inspection credential") { options.aiInspectToken = "inspect"; }
        SUBCASE("help") { options.showHelp = true; }
        auto window = std::make_shared<fake_startup_window>();
        opening card = {};
        card.start(options, window);
        CHECK(window->opened == 0);
        card.start({}, window);
        CHECK(window->opened == 1);
        card.end();
        CHECK(window->closed == 1);
    }

    TEST_CASE("opening - the first presented workspace dismisses the card even with a compile in flight") {
        auto window = std::make_shared<fake_startup_window>();
        opening card = {};
        card.start({}, window);
        REQUIRE(window->activity);
        const auto &activity = *window->activity;
        CHECK(activity.stage() == engine::startup_stage::STARTING);
        window->activity->scanning = true;
        CHECK(activity.stage() == engine::startup_stage::SCANNING);
        window->activity->scanning = false;
        CHECK(activity.stage() == engine::startup_stage::STARTING);
        CHECK_FALSE(card.handoff(true)); // Before the editor layer attaches.
        window->activity->drawn = true;
        CHECK_FALSE(card.handoff(false)); // Swapchain refused the frame.
        window->activity->compiling = true;
        CHECK(activity.stage() == engine::startup_stage::COMPILING);
        CHECK(card.handoff(true));
        CHECK(window->closed == 1);
        CHECK_FALSE(card.handoff(true));
        card.end();
        CHECK(window->closed == 1);
    }

    TEST_CASE("opening - a hidden window that cannot present gets a normal visible restart") {
        testing::log_capture logs = {};
        auto window = std::make_shared<fake_startup_window>();
        opening card = {};
        card.start({}, window);
        REQUIRE(window->activity);
        CHECK_FALSE(card.handoff(false));
        CHECK_FALSE(card.handoff(false)); // Still no workspace. There is no timeout on startup.
        window->activity->drawn = true;
        CHECK_FALSE(card.handoff(false));
        CHECK(card.handoff(false)); // The renderer also refused the retry.
        CHECK(window->closed == 1);
        CHECK_FALSE(window->activity->failed.load());
        CHECK(logs.count(core::log_level::WARN) == 1);
        CHECK(logs.contains(core::log_level::WARN, "Couldn't draw into the editor's window while it was hidden"));
        CHECK_FALSE(logs.contains(core::log_level::WARN, "startup card"));
        card.restart(nullptr);
        window->activity->drawn = true;
        CHECK_FALSE(card.handoff(false));
        CHECK(card.handoff(true));
        CHECK(window->closed == 2);
    }

    TEST_CASE("opening - a failed window logs once and lets the editor show immediately") {
        testing::log_capture logs = {};
        auto window = std::make_shared<fake_startup_window>();
        opening card = {};
        card.start({}, window);
        REQUIRE(window->activity);
        window->activity->failed = true;
        CHECK(card.handoff(false));
        CHECK_FALSE(card.handoff(false));
        card.end();
        CHECK(window->closed == 1);
        CHECK(logs.count(core::log_level::WARN) == 1);
        CHECK(logs.contains(core::log_level::WARN, "startup card"));
    }

    TEST_CASE("opening - restart and fallback keep their own name and closing stops an unfinished card") {
        auto window = std::make_shared<fake_startup_window>();
        {
            opening card = {};
            card.start({}, window);
            REQUIRE(window->activity);
            const auto previous = window->activity;
            previous->drawn = true;
            REQUIRE(card.handoff(true));
            card.restart(nullptr);
            REQUIRE(window->activity);
            CHECK(window->opened == 2);
            CHECK(window->activity != previous);
            previous->compiling = true;
            CHECK(window->activity->stage() == engine::startup_stage::STARTING);
            card.follow("New project", nullptr);
            CHECK(window->name == "New project");
            card.follow("Previous project", nullptr);
            CHECK(window->name == "Previous project");
            CHECK_FALSE(card.handoff(true));
        }
        CHECK(window->closed == 2);
    }
}
