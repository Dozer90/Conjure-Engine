#include "conjure/testing/doctest.h"

#include "conjure/testing/recording_window.h"
#include "conjure/testing/test_environment.h"
#include "bindings_test_support.h"

#include "conjure/bindings/bindings_error.h"
#include "conjure/bindings/native_api_entries.h"
#include "conjure/core/math.h"
#include "conjure/engine/application.h"
#include "conjure/engine/engine_config.h"
#include "conjure/engine/engine_context.h"
#include "conjure/platform/monitor.h"
#include "conjure/platform/null_backend.h"
#include "conjure/platform/window.h"

#include <cstdint>
#include <string>
#include <string_view>

using namespace conjure;
using namespace conjure::bindings;
using namespace conjure::testing;
using namespace bindings_test;

TEST_SUITE("bindings/window_bindings") {

    TEST_CASE("GameWindow - writing the current values calls no platform setters") {
        engine::engine_config config = headless_config();
        bare_fixture fixture = {};
        recording_window window(*fixture.window);
        fixture.context.window = &window;
        fixture.context.config = &config;
        fixture.fill();
        const auto &api = fixture.api();
        for (int32_t full : {0, 1}) {
            REQUIRE(api.window_set_fullscreen(full) == 0);
            window.clear();
            int32_t width = 0;
            int32_t height = 0;
            int32_t fullscreen = 0;
            REQUIRE(api.window_get_state(&width, &height, &fullscreen) == 0);
            CHECK(fullscreen == full);
            const auto length = api.window_get_title(nullptr, 0);
            REQUIRE(length >= 0);
            std::string title(static_cast<usize>(length), ' ');
            REQUIRE(api.window_get_title(title.data(), length) == length);
            CHECK(api.window_set_title(title.data(), length) == 0);
            CHECK(api.window_set_size(width, height) == 0);
            CHECK(api.window_set_fullscreen(fullscreen) == 0);
            CHECK(window.mTitleWrites == 0);
            CHECK(window.mSizeWrites == 0);
            CHECK(window.mFullscreenWrites == 0);
            CHECK(window.is_fullscreen() == (full != 0));
        }
        REQUIRE(api.window_set_fullscreen(0) == 0);
        CHECK(api.window_set_title("Changed", 7) == 0);
        CHECK(api.window_set_size(517, 389) == 0);
        CHECK(window.mTitleWrites == 1);
        CHECK(window.mSizeWrites == 1);
        CHECK(window.mFullscreenWrites == 1);
        CHECK(window.title() == "Changed");
        CHECK(window.window_size().x == 517);
        CHECK(window.window_size().y == 389);
        fixture.context.window = fixture.window.get();
        fixture.fill();
    }

    TEST_CASE("GameWindow - fullscreen follows the centre and defaults to monitor zero") {
        engine::engine_config config = headless_config();
        bare_fixture fixture = {};
        recording_window window(*fixture.window);
        fixture.context.window = &window;
        fixture.context.config = &config;
        fixture.fill();
        window.mMonitors.resize(2);
        for (auto &monitor : window.mMonitors) {
            monitor.currentMode.width = 1000;
            monitor.currentMode.height = 800;
        }
        window.mMonitors[0].position = math::ivec2(0, 0);
        window.mMonitors[1].position = math::ivec2(1000, 0);
        window.mMonitors[1].isPrimary = true;
        window.set_size(math::uvec2(800, 600));
        CONJURE_REQUIRE_OK(window.set_position(math::ivec2(700, 50)));
        REQUIRE(fixture.api().window_set_fullscreen(1) == 0);
        CHECK(window.mFullscreenMonitor == 1);
        REQUIRE(fixture.api().window_set_fullscreen(0) == 0);
        CONJURE_REQUIRE_OK(window.set_position(math::ivec2(-900, 50)));
        REQUIRE(fixture.api().window_set_fullscreen(1) == 0);
        CHECK(window.mFullscreenMonitor == 0);
        fixture.context.window = fixture.window.get();
        fixture.fill();
    }

    TEST_CASE("GameWindow - a minimised window reads the last confirmed windowed size") {
        engine::engine_config config = headless_config();
        bare_fixture fixture = {};
        recording_window window(*fixture.window);
        fixture.context.window = &window;
        fixture.context.config = &config;
        fixture.fill();
        auto &backend = CONJURE_REQUIRE_NOT_NULL(fixture.window->as_null());
        backend.simulate_resize(748, 521);
        SUBCASE("zero dimensions can arrive before minimisation") {
            backend.simulate_resize(0, 0);
        }
        SUBCASE("the monitor size does not replace the windowed size") {
            REQUIRE(fixture.api().window_set_fullscreen(1) == 0);
        }
        backend.simulate_minimise(true);
        int32_t width = 0;
        int32_t height = 0;
        int32_t full = 0;
        REQUIRE(fixture.api().window_get_state(&width, &height, &full) == 0);
        CHECK(width == 748);
        CHECK(height == 521);
        CHECK(fixture.api().window_set_size(width, height) == 0);
        CHECK(window.mSizeWrites == 0);
        fixture.context.window = fixture.window.get();
        fixture.fill();
    }

    TEST_CASE("GameWindow - bad arguments and missing windows change nothing") {
        engine::engine_config config = headless_config();
        bare_fixture fixture = {};
        fixture.context.config = &config;
        fixture.fill();
        const auto &api = fixture.api();
        const auto size = fixture.window->window_size();
        const std::string title(fixture.window->title());
        const int32_t invalid = to_status(bindings_error::INVALID_ARGUMENT);
        CHECK(api.window_set_size(0, 1) == invalid);
        CHECK(api.window_set_size(1, -1) == invalid);
        CHECK(api.window_set_title(nullptr, 2) == invalid);
        CHECK(api.window_set_title("a\0b", 3) == invalid);
        CHECK(api.window_set_fullscreen(2) == invalid);
        CHECK(api.window_get_state(nullptr, nullptr, nullptr) == invalid);
        CHECK(api.window_get_title(nullptr, -1) == invalid);
        CHECK(fixture.window->window_size() == size);
        CHECK(fixture.window->title() == title);
        fixture.context.window = nullptr;
        fixture.fill();
        CHECK(api.window_set_fullscreen(1) == to_status(bindings_error::NOT_SUPPORTED));
    }

    TEST_CASE("GameWindow - a size set in fullscreen waits for windowed mode [dotnet]" * doctest::timeout(120)) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        managed_app fixture = {};
        const auto id = fixture.attach(fixture.create("Window"), "Conjure.TestScripts.FullscreenSizeProbe");
        CHECK(fixture.field_i64(id, "Passed") == 1);
        const auto &window = CONJURE_REQUIRE_NOT_NULL(fixture.app().context().window);
        CHECK(window.window_size() == math::uvec2(800, 500));
    }

    TEST_CASE("GameWindow - the managed properties reach the null window [dotnet]" * doctest::timeout(120)) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        managed_app fixture = {};
        const auto entity = fixture.create("Window");
        const auto script = fixture.attach(entity, "Conjure.TestScripts.WindowProbe");
        CHECK(fixture.field_i64(script, "Passed") == 1);
        const auto &window = CONJURE_REQUIRE_NOT_NULL(fixture.app().context().window);
        CHECK(window.title() == "Café λ");
        CHECK(window.window_size().x == 812);
        CHECK(window.window_size().y == 477);
        CHECK_FALSE(window.is_fullscreen());
    }
}
