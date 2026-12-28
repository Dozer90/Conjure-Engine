#include "conjure/testing/doctest.h"

#include "conjure/testing/golden_image.h"
#include "conjure/testing/log_capture.h"
#include "conjure/testing/temp_directory.h"
#include "conjure/testing/test_environment.h"
#include "conjure/testing/ui_golden.h"
#include "support_engine_child_runner.h"

#include "conjure/core/image.h"

#include <filesystem>
#include <optional>
#include <string>
#include <system_error>

using namespace conjure;
using namespace conjure::testing;

namespace {
    /// <summary>
    /// A 64x64 HUD where the ordinary RGBA limits alone pass. Check both the output and the on-disk reference.
    /// </summary>
    void check_hud_failure(u32 changedPixels, core::rgba8 changedColour) {
        log_capture logs = {};
        temp_directory scratch("ui_golden");
        golden_options options = {};
        options.referenceRoot = scratch.file("reference");
        options.outputRoot = scratch.file("output");
        options.referenceFormat = golden_reference_format::PNG;
        options.channelTolerance = UI_GOLDEN_LIMITS.channelTolerance;
        options.maxMismatchFraction = static_cast<f32>(UI_GOLDEN_LIMITS.maxMismatchedPixels) / (64.0f * 64.0f);
        options.maxMeanAbsoluteError = UI_GOLDEN_LIMITS.maxMeanAbsoluteError;

        core::image reference(64, 64);
        reference.fill({100, 100, 100, 255});
        const auto path = golden_image::reference_path("hud", options);
        std::error_code failure = {};
        std::filesystem::create_directories(path.parent_path(), failure);
        REQUIRE_FALSE(failure);
        CONJURE_REQUIRE_OK(reference.save_png(path));

        core::image actual = reference;
        for (u32 index = 0; index < changedPixels; ++index) {
            actual.set_pixel(index % 64, index / 64, changedColour);
        }
        REQUIRE(golden_image::compare_images(reference, actual, options).passed);
        options.requireUiLimits = true;
        const golden_result verdict = golden_image::compare("hud", actual, options);
        const auto stored = core::image::load_file(path);
        CONJURE_REQUIRE_OK(stored);
        if (environment().updateGoldens) {
            CHECK_MESSAGE(verdict.passed, verdict.message);
            CHECK(verdict.referenceWritten);
            CHECK(stored.value() == actual);
            CHECK(verdict.actualPath.empty());
            CHECK(verdict.diffPath.empty());
            return;
        }
        CHECK_FALSE(verdict.passed);
        CHECK_FALSE(verdict.referenceWritten);
        CHECK(stored.value() == reference);
        const auto saved = core::image::load_file(verdict.actualPath);
        const auto diff = core::image::load_file(verdict.diffPath);
        CONJURE_REQUIRE_OK(saved);
        CONJURE_REQUIRE_OK(diff);
        CHECK(saved.value() == actual);
        CHECK(diff.value() == golden_image::make_diff(reference, actual));
    }
}

TEST_SUITE("testing/ui_golden") {
    TEST_CASE("ui_golden - nine touching mismatches alone write a diff") {
        check_hud_failure(9, {104, 100, 100, 255});
    }

    TEST_CASE("ui_golden - a colour mean failure alone writes a diff") {
        // 1200 / 4096 > 0.25, but averaging over four channels gives about 0.22.
        check_hud_failure(1200, {101, 101, 101, 255});
    }

    TEST_CASE("ui_golden - an alpha mean failure alone writes a diff") {
        check_hud_failure(1200, {100, 100, 100, 254});
    }

    TEST_CASE("ui_golden - update mode replaces all three failing HUD references") {
        const auto run = run_support_engine_program(
          CONJURE_SUPPORT_ENGINE_TESTS_PATH,
          {
            "-tc=ui_golden - nine touching mismatches alone write a diff,"
            "ui_golden - a colour mean failure alone writes a diff,"
            "ui_golden - an alpha mean failure alone writes a diff",
            "--conjure-isolated",
            "--conjure-update-golden",
          }
        );
        CHECK_MESSAGE(run.exitCode == 0, run.standardOutput);
        CHECK(selected_case_count(run.standardOutput) == std::optional<u32>(3));
    }
}
