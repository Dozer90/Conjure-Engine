#pragma once

#include "conjure/testing/headless_engine.h"

#include "conjure/core/image.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"

#include <filesystem>
#include <string>
#include <string_view>

// Golden-image comparison (docs/design/08_testing.md 2.3, 3.5, 4.6, D11). compare() loads the reference
// image of a scene (lossless JPEG XL by default, PNG on request), measures the actual image against it with
// per-channel tolerance, mismatching-pixel fraction and mean absolute error, and writes actual.png / diff.png
// into the test output root on a failure. --conjure-update-golden (environment().updateGoldens) writes the
// actual image as the reference, in the reference's format, whenever the reference is missing, unreadable or
// fails the comparison (a size mismatch included), and the result then passes with a WARN; a passing
// comparison never rewrites anything. The pure comparison runs everywhere; JPEG XL references are read and
// written by the renderer module, so a build without it reports every .jxl reference as unreadable and cannot
// write one.
//
// The default limits (D11) accept a small, wholly wrong region: a pixel counts once however far off it is, so
// up to 0.5 % of the pixels may differ by 255 in every colour channel while the mean absolute error stays at or
// below 0.956, under its 1.0 limit. At 640x360 that is about 1,150 pixels, a 33x33 block, and the self-test pins
// that verdict. Reviewing the reference images of a pull request (08_testing.md 6.2) is the guard against a small
// missing object.
//
// render_headless() produces the actual image (W5-GOLDEN-NIGHTLY-C): a headless_engine on the software adapter
// of the backend backendName names ("d3d12": WARP, "vulkan": the CPU driver the Vulkan loader picks, lavapipe in
// CI), its camera views drawn into a width x height off-screen target, the scene stepped settleFrames frames at
// 1/60 s and the target read back. It builds a headless_engine of its own, so no other fixture may be alive
// while it runs, and a fixture failure (an unallowed ERROR, a leak, a frame that fails) fails the calling case
// as it would any fixture. render_offscreen() is the same behind the CONJURE_TEST_GOLDEN_IMAGES gate.
//
//   golden_options options = {};
//   options.backendName = std::string(golden_image::platform_backend_name());
//   const core::result<core::image> actual = golden_image::render_offscreen(scenePath, options);
//   CONJURE_REQUIRE_OK(actual);
//   golden_result verdict = golden_image::compare("pbr_spheres", actual.value(), options);
//   CHECK_MESSAGE(verdict.passed, verdict.message);

namespace conjure::testing {

    /// <summary>
    /// The file format of a golden reference (golden_options::referenceFormat). JPEG_XL is the repository's image
    /// standard: lossless, tagged sRGB, decoded and encoded by the renderer module. PNG is read and written by
    /// core::image everywhere.
    /// </summary>
    enum class golden_reference_format : u8 {
        JPEG_XL,                                        // reference/<scene>/<backend>.jxl
        PNG                                             // reference/<scene>/<backend>.png
    };

    struct golden_options {
        u8 channelTolerance = 3;                        // per channel, out of 255
        f32 maxMismatchFraction = 0.005f;               // pixels with any channel beyond the tolerance
        f32 maxMeanAbsoluteError = 1.0f;                // over every channel of every pixel
        u32 width = 640;
        u32 height = 360;
        u32 settleFrames = 3;                           // frames render_headless steps before the read-back
        bool aoDebugView = false;                       // render the ambient-occlusion debug view (ssao_only)
        std::string backendName = "null";               // reference/<scene>/<backend>.<format>; rendering needs
                                                        // "d3d12" or "vulkan" (platform_backend_name())
        golden_reference_format referenceFormat = golden_reference_format::JPEG_XL;
        std::filesystem::path referenceRoot = {};       // empty = <repo>/tests/golden/reference
        std::filesystem::path outputRoot = {};          // empty = environment().outputRoot / "golden"
        std::filesystem::path projectDirectory = {};    // the project render_headless mounts; empty = an
                                                        // in-memory project (the scene path is then absolute)
        register_systems_fn registerSystems = nullptr;  // the scene's own systems (startup step 18), or null
        bool requireUiLimits = false;                  // also limit RGB, alpha, mismatches and clusters for a HUD
    };

    struct golden_result {
        bool passed = false;
        bool referenceMissing = false;                  // no reference (written when updateGoldens)
        bool referenceWritten = false;                  // update mode stored the actual image as reference
                                                        // (it was missing, unreadable or failed the comparison)
        bool dimensionMismatch = false;
        u32 mismatchPixelCount = 0;
        f32 mismatchFraction = 0.0f;
        f32 meanAbsoluteError = 0.0f;
        std::filesystem::path referencePath = {};
        std::filesystem::path actualPath = {};          // written on failure; empty when update mode wrote
                                                        // the reference instead
        std::filesystem::path diffPath = {};            // written on a same-size mismatch
        std::string message = {};                       // one line a CHECK_MESSAGE can print
    };

    class golden_image {
        public:
            /// <summary>
            /// render_headless behind the golden gate: fails with UNSUPPORTED when golden images are disabled in
            /// this build (environment().goldenEnabled, CONJURE_TEST_GOLDEN_IMAGES), and otherwise renders and
            /// fails exactly as render_headless does.
            /// </summary>
            [[nodiscard]] static core::result<core::image> render_offscreen(
              const std::filesystem::path &scenePath,
              const golden_options &options
            );

            /// <summary>
            /// Renders a scene through a headless_engine on the software adapter of the backend backendName
            /// names ("d3d12" or "vulkan"), into a width x height off-screen target showing the lit picture or,
            /// with aoDebugView, the ambient-occlusion debug view. The fixture mounts projectDirectory (none when
            /// empty), installs registerSystems, loads scenePath (as headless_engine::load_scene takes it, in its
            /// generic form: with a project, project-relative, scheme-qualified or absolute; without one,
            /// absolute only), steps settleFrames frames at 1/60 s and reads the target back as RGBA8. Without
            /// the golden gate. Fails, before any fixture is built, with INVALID_ARGUMENT for a zero size, a
            /// size above engine::MAX_OFFSCREEN_EXTENT, a backend name other than "d3d12" or "vulkan" (the
            /// "null" default included) and a scene path that is not absolute (a scheme-qualified one included)
            /// while projectDirectory is empty; with engine::project::load's error for a projectDirectory that
            /// does not load; with UNSUPPORTED in a build without the renderer or without that backend; and with
            /// the device's error when the backend's software adapter cannot be created. After a fixture was
            /// built, with UNSUPPORTED when its renderer did not start (no shader index in this build), with
            /// what load_scene fails with, and with INVALID_STATE when no camera of the scene drew a view in
            /// those frames (settleFrames 0 included): it never returns an image nothing was rendered into.
            /// Main thread only, with no other headless_engine alive; a fixture failure (a project whose settings
            /// the engine refuses, an unallowed ERROR, a leak) fails the calling case.
            /// </summary>
            [[nodiscard]] static core::result<core::image> render_headless(
              const std::filesystem::path &scenePath,
              const golden_options &options
            );

            /// <summary>
            /// The backend name of the platform's software device (headless_engine's
            /// platform_software_backend()): "d3d12" on Windows, "vulkan" elsewhere.
            /// </summary>
            [[nodiscard]] static std::string_view platform_backend_name() noexcept;

            /// <summary>
            /// Compares 'actual' with reference_path(sceneName, options) (3.5). A missing or unreadable
            /// reference fails (a .jxl that is not JPEG XL, or any .jxl in a build without the renderer, is
            /// unreadable), and a dimension mismatch fails without a diff. On failure actual.png (and
            /// diff.png when sizes agree) land in outputRoot/<scene>/<backend>/. With
            /// environment().updateGoldens, a reference that is missing, unreadable or fails the comparison
            /// (a size mismatch included) is written from the actual image instead, in referenceFormat (JPEG XL:
            /// lossless, tagged sRGB), nothing lands in the output directory and the result passes with a WARN;
            /// a reference that cannot be written (a JPEG XL one in a build without the renderer) fails with the
            /// reason in the message. A passing comparison never rewrites.
            /// </summary>
            [[nodiscard]] static golden_result compare(
              std::string_view sceneName,
              const core::image &actual,
              const golden_options &options
            );

            /// <summary>
            /// The pure comparison: no files are read or written. Passes iff the dimensions agree,
            /// mismatchFraction &lt;= maxMismatchFraction and meanAbsoluteError &lt;= maxMeanAbsoluteError, so a
            /// small, wholly wrong region passes the defaults (see the file comment).
            /// </summary>
            [[nodiscard]] static golden_result compare_images(
              const core::image &reference,
              const core::image &actual,
              const golden_options &options
            );

            /// <summary>
            /// Per channel max(|reference - actual|, |alpha delta|) x 8, clamped to 255, alpha opaque: an
            /// alpha-only difference shows as grey. Empty when the dimensions differ.
            /// </summary>
            [[nodiscard]] static core::image make_diff(const core::image &reference, const core::image &actual);

            /// <summary>
            /// reference/<sceneName>/<backend>.jxl, or .png with referenceFormat PNG, under options.referenceRoot
            /// (or the repository default).
            /// </summary>
            [[nodiscard]] static std::filesystem::path reference_path(
              std::string_view sceneName,
              const golden_options &options
            );

            /// <summary>
            /// outputRoot/<sceneName>/<backend>/ (or the environment default).
            /// </summary>
            [[nodiscard]] static std::filesystem::path output_directory(
              std::string_view sceneName,
              const golden_options &options
            );
    };
}
