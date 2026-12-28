#pragma once

#include "conjure/core/error.h"
#include "conjure/core/image.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"

#include <filesystem>
#include <string>

namespace conjure::core::jobs {
    class job_system;
}

namespace conjure::testing {

    /// <summary>
    /// UI goldens (04b 3.16.12 and 19 21.4). Any channel can put a pixel over the limit. Mean error is measured
    /// over RGB alone so an opaque alpha channel cannot hide a change across a whole fill.
    /// </summary>
    struct ui_golden_limits {
        u8 channelTolerance = 3;
        u32 maxMismatchedPixels = 64;
        u32 maxCluster = 8;
        f32 maxMeanAbsoluteError = 0.25f;
    };

    inline constexpr ui_golden_limits UI_GOLDEN_LIMITS = {};
    inline constexpr u32 GOLDEN_JXL_EFFORT = 7;

    /// <summary>
    /// The largest cluster counts diagonal neighbours. The two means are out of 255.
    /// </summary>
    struct ui_golden_comparison {
        bool passed = false;
        bool dimensionMismatch = false;
        bool identical = false;
        u32 mismatchedPixels = 0;
        u32 largestCluster = 0;
        f32 meanAbsoluteError = 0.0f;
        f32 alphaMeanAbsoluteError = 0.0f;
        std::string message = {};
    };

    /// <summary>
    /// Apply the UI limits. For a HUD with transparency also bound alpha's mean independently.
    /// </summary>
    [[nodiscard]] ui_golden_comparison compare_ui_images(
      const core::image &reference,
      const core::image &actual,
      const ui_golden_limits &limits = UI_GOLDEN_LIMITS,
      bool checkAlpha = false
    );

    /// <summary>
    /// Check the JPEG XL signature and read the reference as sRGB. The kit passes INVALID_ARGUMENT for a wrong type.
    /// </summary>
    [[nodiscard]] core::result<core::image> load_golden_jxl(
      const std::filesystem::path &path,
      core::jobs::job_system *jobs = nullptr,
      core::error_code wrongFormat = core::error_code::PARSE_FAILURE
    );

    /// <summary>
    /// Atomically replace a lossless sRGB reference, creating its folder as needed.
    /// </summary>
    [[nodiscard]] core::result<void> save_golden_jxl(
      const core::image &image,
      const std::filesystem::path &path,
      core::jobs::job_system *jobs = nullptr
    );
}
