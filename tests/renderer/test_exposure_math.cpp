#include "conjure/testing/doctest.h"

#include "renderer/exposure_math.h"

#include "conjure/core/types.h"

#include <cmath>
#include <optional>

// Exposure formulas (docs/design/02_renderer.md R11, 3.8, 10 "test_exposure_math"): EV100 from
// luminance with the 12.5 calibration constant, the 1 / (1.2 * 2^EV) exposure and the asymmetric
// adaptation step the exposure_adapt shader implements.

using namespace conjure;
using namespace conjure::renderer;

TEST_SUITE("renderer/exposure_math") {

    TEST_CASE("exposure - ev100_from_luminance and luminance_from_ev100 invert each other") {
        // L = 12.5 / 100 cd/m^2 is EV 0 by definition.
        CHECK(exposure::ev100_from_luminance(0.125f) == doctest::Approx(0.0f).epsilon(1.0e-5));
        CHECK(exposure::luminance_from_ev100(0.0f) == doctest::Approx(0.125f));
        CHECK(exposure::ev100_from_luminance(0.25f) == doctest::Approx(1.0f));
        CHECK(exposure::ev100_from_luminance(1280.0f) == doctest::Approx(std::log2(1280.0f * 8.0f)));
        for (const f32 ev : {-10.0f, -3.5f, 0.0f, 4.25f, 12.0f, 16.0f}) {
            CAPTURE(ev);
            CHECK(
              exposure::ev100_from_luminance(exposure::luminance_from_ev100(ev)) == doctest::Approx(ev).epsilon(1.0e-4)
            );
        }
    }

    TEST_CASE("exposure - a non-positive luminance clamps instead of producing -inf") {
        const f32 zero = exposure::ev100_from_luminance(0.0f);
        CHECK(std::isfinite(zero));
        const f32 negative = exposure::ev100_from_luminance(-5.0f);
        CHECK(std::isfinite(negative));
        CHECK(negative == zero);
    }

    TEST_CASE("exposure - exposure_from_ev100 is 1 / (1.2 * 2^EV)") {
        CHECK(exposure::exposure_from_ev100(0.0f) == doctest::Approx(1.0f / 1.2f));
        CHECK(exposure::exposure_from_ev100(1.0f) == doctest::Approx(1.0f / 2.4f));
        CHECK(exposure::exposure_from_ev100(-1.0f) == doctest::Approx(1.0f / 0.6f));
        CHECK(exposure::exposure_from_ev100(12.0f) == doctest::Approx(1.0f / (1.2f * 4096.0f)));
        // Doubling the EV halves the exposure.
        for (f32 ev = -8.0f; ev < 16.0f; ev += 1.0f) {
            CHECK(
              exposure::exposure_from_ev100(ev + 1.0f) == doctest::Approx(exposure::exposure_from_ev100(ev) * 0.5f)
            );
        }
    }

    TEST_CASE("exposure - thirty and 120 frames approach the same EV in one second") {
        const auto advance = [](u32 frames, f32 start, f32 target) {
            f32 ev = start;
            for (u32 frame = 0; frame < frames; ++frame) {
                ev = exposure::adapt_ev100(ev, target, 1.0f / static_cast<f32>(frames), 3.0f, 1.0f);
            }
            return ev;
        };
        for (const u32 count : {30u, 120u}) {
            CAPTURE(count);
            CHECK(advance(count, 0.0f, 2.0f) == doctest::Approx(2.0f * (1.0f - std::exp(-3.0f))).epsilon(1.0e-5));
            CHECK(advance(count, 2.0f, 0.0f) == doctest::Approx(2.0f * std::exp(-1.0f)).epsilon(1.0e-5));
        }
    }

    TEST_CASE("exposure - a new first view cannot take a returning camera's history from a full queue") {
        exposure::histories histories = {};
        histories.enable_local();
        for (u32 i = 1; i <= MAX_VIEWS; ++i) {
            CHECK(histories.select(1, i, {}, static_cast<f32>(i)).slot == i - 1);
        }
        for (u32 i = 1; i < MAX_VIEWS; ++i) {
            histories.reserve(2, i, {});
        }
        const auto incoming = histories.select(2, MAX_VIEWS + 1, {}, std::nullopt);
        CHECK(incoming.slot == MAX_VIEWS - 1);
        CHECK(incoming.reset);
        CHECK_FALSE(incoming.seed.has_value());
        for (u32 i = MAX_VIEWS - 1; i > 0; --i) {
            const auto step = histories.select(2, i, {}, std::nullopt);
            CHECK(step.slot == i - 1);
            CHECK(step.seed == static_cast<f32>(i));
        }
    }

    TEST_CASE("exposure - a capture and replacement target preserve the game's manual zero") {
        exposure::histories histories = {};
        const render_target_id game = {1, 1};
        const render_target_id capture = {2, 1};
        const render_target_id replacement = {2, 2};
        histories.remember(0, 1, 7, game, -2.0f);
        histories.remember(1, 2, 7, game, 0.0f);
        histories.enable_local();
        const auto picture = histories.select(3, 7, capture, std::nullopt);
        REQUIRE(picture.advance);
        CHECK_FALSE(picture.seed.has_value());
        const auto next = histories.select(4, 7, game, std::nullopt);
        REQUIRE(next.seed.has_value());
        CHECK(*next.seed == 0.0f);
        CHECK(next.slot == 1);
        CHECK(next.slot != picture.slot);
        CHECK_FALSE(histories.select(4, 7, game, std::nullopt).advance);
        CHECK(histories.select(4, 7, replacement, std::nullopt).reset);
        CHECK_FALSE(histories.select(5, 7, game, std::nullopt).reset);
        histories.forget(7);
        CHECK_FALSE(histories.local());
        histories.enable_local();
        CHECK(histories.select(6, 7, game, std::nullopt).reset);
        CHECK(histories.select(6, 7, capture, std::nullopt).reset);
        histories.forget(capture);
        CHECK(histories.local());
        CHECK_FALSE(histories.select(7, 7, game, std::nullopt).reset);
        histories.forget(game);
        CHECK_FALSE(histories.local());
    }

    TEST_CASE("exposure - adapt_ev100 approaches the target with the up or down speed") {
        // Brightening uses the up speed: after one second at speed 3 the step is 1 - e^-3.
        const f32 up = exposure::adapt_ev100(0.0f, 10.0f, 1.0f, 3.0f, 1.0f);
        CHECK(up == doctest::Approx(10.0f * (1.0f - std::exp(-3.0f))));
        // Darkening uses the down speed: after one second at speed 1 the step is 1 - e^-1.
        const f32 down = exposure::adapt_ev100(10.0f, 0.0f, 1.0f, 3.0f, 1.0f);
        CHECK(down == doctest::Approx(10.0f * std::exp(-1.0f)));
        // No time passes: no change. A long time: the target.
        CHECK(exposure::adapt_ev100(2.0f, 7.0f, 0.0f, 3.0f, 1.0f) == doctest::Approx(2.0f));
        CHECK(exposure::adapt_ev100(2.0f, 7.0f, 1000.0f, 3.0f, 1.0f) == doctest::Approx(7.0f));
        CHECK(exposure::adapt_ev100(7.0f, 2.0f, 1000.0f, 3.0f, 1.0f) == doctest::Approx(2.0f));
        // Already there: stays.
        CHECK(exposure::adapt_ev100(4.0f, 4.0f, 0.5f, 3.0f, 1.0f) == doctest::Approx(4.0f));
        // The step never overshoots.
        f32 value = 0.0f;
        for (u32 step = 0; step < 100; ++step) {
            value = exposure::adapt_ev100(value, 5.0f, 0.1f, 3.0f, 1.0f);
            CHECK(value <= 5.0f + 1.0e-5f);
        }
        CHECK(value == doctest::Approx(5.0f).epsilon(1.0e-3));
    }
}
