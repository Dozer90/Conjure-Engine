#pragma once

#include "conjure/testing/soft_raster.h"

#include "editor_test_support.h"

#include "conjure/core/image.h"
#include "conjure/core/jobs/job_system.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"
#include "conjure/editor/kit/kit_context.h"
#include "conjure/editor/kit/layout.h"
#include "conjure/editor/theme.h"

#include <array>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

// The widget kit's goldens (docs/design/04b_editor_widget_kit.md 3.16.10 item 5, "Visual"): an editor frame drawn
// headless, rasterised on the CPU by soft_raster (deterministic bytes for the same draw data), and compared with a
// reference image under the kit's own limits (KIT_LIMITS, 3.16.12), not the GPU limits of docs/design/08_testing.md
// D11: a CPU rasteriser has no rasteriser noise to absorb, so only scattered pixels may differ (ImGui's approximate
// reciprocal square root in its anti-aliased edges and libm differ between processors), never a cluster of them, so a
// missing icon or a missing border fails. The references are lossless JPEG XL files, the repository's image standard,
// in an ordinary folder of the repository, tests/editor/data/kit_golden/<name>/<variant>.jxl, outside git LFS
// (3.16.12), read and written with the renderer's codec (conjure/renderer/jpeg_xl.h). --conjure-update-golden writes a
// reference whenever its pixels differ at all (so an intended change shows in the pull request's images, even one the
// limits would pass). A failing comparison leaves actual.png and diff.png (the difference, eight times) under
// <test output>/kit_golden/<name>/<variant>/, PNG so that any image viewer opens them, and every comparison first
// removes the ones an earlier run left there. Without the renderer module the references cannot be read: the cases
// that compare them compile with it only.
//
// What differs between runs or builds by design (a wall clock, a frame time, the build's configuration) is masked
// before the comparison: mask_area() paints a fixed hatch over it in the actual image, so the reference holds the
// same hatch and the rest of the frame is compared to the pixel. text_mask() gives the pixels the frame drew text in,
// which tools/kit_triptych.py hatches in the owner's mockup comparison.
//
// Main thread, with a current ImGui context whose last frame ended (ImGui::GetDrawData()).

namespace kit_test {

    /// <summary>
    /// A built-in theme, the name its golden files take ("Deep Ocean", "deep_ocean") and the name of the owner's render
    /// of the mockup in it ("deep-ocean", docs/assets/editor_mockup/deep-ocean.jxl).
    /// </summary>
    struct golden_theme {
        std::string_view name = {};
        std::string_view file = {};
        std::string_view mockup = {};
    };

    /// <summary>
    /// The six built-in themes in the order the goldens draw them.
    /// </summary>
    inline constexpr std::array<golden_theme, 6> GOLDEN_THEMES = {{
        {"Midnight", "midnight", "midnight"},
        {"Autumn", "autumn", "autumn"},
        {"Deep Ocean", "deep_ocean", "deep-ocean"},
        {"Aurora", "aurora", "aurora"},
        {"Synthwave", "synthwave", "synthwave"},
        {"High contrast", "high_contrast", "high-contrast"},
    }};

    /// <summary>
    /// The UI scales the goldens are drawn at (3.16.10 item 5: 100 % and 150 %).
    /// </summary>
    inline constexpr std::array<conjure::f32, 2> GOLDEN_SCALES = {1.0f, 1.5f};

    /// <summary>
    /// The two greys of the mask's hatch: masked pixels compare equal and read as masked in a reference.
    /// </summary>
    inline constexpr conjure::core::rgba8 MASK_LIGHT = {0x5a, 0x5a, 0x5a, 0xff};
    inline constexpr conjure::core::rgba8 MASK_DARK = {0x3c, 0x3c, 0x3c, 0xff};

    /// <summary>
    /// The period of the mask's diagonal hatch, in pixels (half of it in each grey).
    /// </summary>
    inline constexpr conjure::u32 MASK_PERIOD = 8;

    /// <summary>
    /// The colours of text_mask(): white where the frame drew text, black elsewhere.
    /// </summary>
    inline constexpr conjure::core::rgba8 TEXT_MASK_ON = {0xff, 0xff, 0xff, 0xff};
    inline constexpr conjure::core::rgba8 TEXT_MASK_OFF = {0x00, 0x00, 0x00, 0xff};

    /// <summary>
    /// Shows a built-in theme at a UI scale with the bundled fonts, as the editor would: the editor's active theme
    /// (user settings, then sync_themes), the kit's tokens at the scale and the fonts from 'fonts' baked at it (the
    /// typography, not fixed metrics, measures from then on). Outside an ImGui frame. 'fonts' is
    /// editor_test::bundled_font_folder().
    /// </summary>
    void show_builtin_theme(
      editor_test::headless_editor &editor,
      conjure::editor::kit::kit_context &kit,
      std::string_view theme,
      conjure::f32 scale,
      const std::filesystem::path &fonts
    );

    /// <summary>
    /// A frame on the CPU: its pixels and the rasteriser's counters.
    /// </summary>
    struct frame_capture {
        conjure::core::image image = {};
        conjure::testing::raster_stats stats = {};
    };

    /// <summary>
    /// The current ImGui context's last frame rasterised at its display size: the target cleared to 'backdrop', then
    /// every draw list of ImGui::GetDrawData() drawn with the font atlas as the one texture (the kit's text, icons and
    /// shapes all sample it). A command on another texture samples magenta and counts in stats.unknownTextures.
    /// </summary>
    [[nodiscard]] frame_capture capture_frame(const conjure::editor::theme_colour &backdrop);

    /// <summary>
    /// The pixels of 'source' inside 'area', its edges rounded outwards to whole pixels and clamped to the image; an
    /// empty image when nothing of the area lies on it.
    /// </summary>
    [[nodiscard]] conjure::core::image crop(const conjure::core::image &source, const conjure::editor::kit::rect &area);

    /// <summary>
    /// Paints 'area' (rounded outwards to whole pixels, clamped to the image) with the mask's hatch: MASK_LIGHT and
    /// MASK_DARK in diagonal bands MASK_PERIOD / 2 wide, placed by the image's own coordinates, so the same area masks
    /// to the same bytes whatever it held.
    /// </summary>
    void mask_area(conjure::core::image &image, const conjure::editor::kit::rect &area);

    /// <summary>
    /// Where the last frame drew text, as a width x height image in TEXT_MASK_ON and TEXT_MASK_OFF: the bounds of
    /// every triangle that samples a glyph of the font atlas (neither its white pixel, which shapes and icons sample,
    /// nor its baked lines), clipped to its command's rectangle, in the display's pixels.
    /// </summary>
    [[nodiscard]] conjure::core::image text_mask(conjure::u32 width, conjure::u32 height);

    /// <summary>
    /// Marks 'area' (rounded outwards, clamped) in a text_mask() image as masked too, so the triptych hatches what the
    /// golden masked.
    /// </summary>
    void add_to_text_mask(conjure::core::image &textMask, const conjure::editor::kit::rect &area);

    /// <summary>
    /// The effort a reference is encoded at, libjxl's default (1 fastest .. 10 smallest; a lossless file holds the same
    /// pixels at every effort). On the Deep Ocean layout at 150 % (2400 x 1300) in a Debug build on eight workers,
    /// effort 2 wrote 434,730 bytes in 0.3 s, effort 4 345,381 in 2 s, effort 7 232,852 in 9 s and effort 9 217,340 in
    /// 35 s, against 308,810 for the PNG the reference was before.
    /// </summary>
    inline constexpr conjure::u32 REFERENCE_EFFORT = 7;

    /// <summary>
    /// Reads a lossless image the goldens keep (a reference, a render of the owner's mockup): a JPEG XL file, decoded
    /// as it is stored (it is tagged sRGB), on 'jobs' when it has workers. Fails with NOT_FOUND when the file does not
    /// exist, IO_FAILURE when it cannot be read, INVALID_ARGUMENT when it is not JPEG XL (a PNG under a .jxl name
    /// included), as texture_asset::decode when the decoder refuses it, and with UNSUPPORTED in a build without the
    /// renderer module.
    /// </summary>
    [[nodiscard]] conjure::core::result<conjure::core::image> load_jpeg_xl(
      const std::filesystem::path &path,
      conjure::core::jobs::job_system *jobs = nullptr
    );

    /// <summary>
    /// Writes 'image' as a reference: lossless JPEG XL tagged sRGB at REFERENCE_EFFORT, on 'jobs' when it has workers
    /// (the bytes are the same either way), creating its folder. Fails with IO_FAILURE when the folder or the file
    /// cannot be written, as encode_jpeg_xl when the encoder fails, and with UNSUPPORTED in a build without the
    /// renderer module.
    /// </summary>
    [[nodiscard]] conjure::core::result<void> save_jpeg_xl(
      const conjure::core::image &image,
      const std::filesystem::path &path,
      conjure::core::jobs::job_system *jobs = nullptr
    );

    /// <summary>
    /// The folder of the kit's golden references: tests/editor/data/kit_golden.
    /// </summary>
    [[nodiscard]] std::filesystem::path golden_reference_root();

    /// <summary>
    /// The owner's render of the mockup in a theme: docs/assets/editor_mockup/<mockup>.jxl (the README there).
    /// </summary>
    [[nodiscard]] std::filesystem::path mockup_render_of(const golden_theme &theme);

    /// <summary>
    /// The folder a failing comparison writes its actual and difference images under: <test output>/kit_golden.
    /// </summary>
    [[nodiscard]] std::filesystem::path golden_output_root();

    /// <summary>
    /// A theme and scale's variant, the reference's file stem: "<theme file>_<percent>" ("midnight_100",
    /// "deep_ocean_150").
    /// </summary>
    [[nodiscard]] std::string golden_variant(std::string_view themeFile, conjure::f32 scale);

    /// <summary>
    /// The kit goldens' limits (3.16.12): a pixel mismatches when a channel differs by more than channelTolerance;
    /// at most maxMismatchedPixels may, none of them in an 8-connected cluster of more than maxCluster pixels, and the
    /// mean absolute error over the colour channels (alpha left out: it is opaque in both) stays at or below
    /// maxMeanAbsoluteError, so a change of a whole fill within the tolerance fails too.
    /// </summary>
    struct kit_limits {
        conjure::u8 channelTolerance = 3;
        conjure::u32 maxMismatchedPixels = 64;
        conjure::u32 maxCluster = 8;
        conjure::f32 maxMeanAbsoluteError = 0.25f;
    };

    /// <summary>
    /// The limits every kit golden is compared under.
    /// </summary>
    inline constexpr kit_limits KIT_LIMITS = {};

    /// <summary>
    /// The verdict of compare_kit_images().
    /// </summary>
    struct kit_comparison {
        bool passed = false;
        bool dimensionMismatch = false;
        bool identical = false;                         // every byte equal
        conjure::u32 mismatchedPixels = 0;
        conjure::u32 largestCluster = 0;                // pixels of the largest 8-connected cluster of mismatches
        conjure::f32 meanAbsoluteError = 0.0f;          // over the colour channels of every pixel
        std::string message = {};                       // one line a CHECK_MESSAGE can print
    };

    /// <summary>
    /// Compares two images under 'limits' (pure: no files). Images of different sizes fail at once.
    /// </summary>
    [[nodiscard]] kit_comparison compare_kit_images(
      const conjure::core::image &reference,
      const conjure::core::image &actual,
      const kit_limits &limits = KIT_LIMITS
    );

    /// <summary>
    /// Where one golden's files are: its reference and the folder its failure images go to.
    /// </summary>
    struct golden_files {
        std::filesystem::path reference = {};
        std::filesystem::path output = {};
    };

    /// <summary>
    /// The files of the golden 'name' in 'variant': <golden_reference_root()>/<name>/<variant>.jxl and
    /// <golden_output_root()>/<name>/<variant>/.
    /// </summary>
    [[nodiscard]] golden_files golden_files_of(std::string_view name, std::string_view variant);

    /// <summary>
    /// The outcome of check_golden_files().
    /// </summary>
    struct golden_check {
        bool passed = false;
        bool referenceWritten = false;                  // update mode wrote the reference
        kit_comparison comparison = {};
        std::filesystem::path actualPath = {};          // written when the check failed
        std::filesystem::path diffPath = {};            // written when a comparison of the same size failed
        std::string message = {};
    };

    /// <summary>
    /// Checks 'actual' against the reference of 'files' (load_jpeg_xl) under KIT_LIMITS, decoding and encoding on
    /// 'jobs' when it has workers. It first removes the actual.png and diff.png an earlier run left in the output
    /// folder. Without 'update' a missing or unreadable reference, a size mismatch or a comparison past the limits
    /// fails and writes actual.png (and diff.png when the sizes agree). With 'update' the reference is written from
    /// 'actual' (save_jpeg_xl) whenever it is missing, unreadable or differs in any pixel (a WARN, and the check passes
    /// when the write succeeds); a reference equal to 'actual' is left untouched.
    /// </summary>
    [[nodiscard]] golden_check check_golden_files(
      const golden_files &files,
      const conjure::core::image &actual,
      bool update,
      conjure::core::jobs::job_system *jobs = nullptr
    );

    /// <summary>
    /// check_golden_files() on golden_files_of(name, variant), in update mode with --conjure-update-golden.
    /// </summary>
    [[nodiscard]] golden_check check_golden(
      std::string_view name,
      std::string_view variant,
      const conjure::core::image &actual,
      conjure::core::jobs::job_system *jobs = nullptr
    );

    /// <summary>
    /// The width an image's content takes: one past its last column that differs from its rightmost column, so the
    /// columns cut off by a crop to it only repeat the rightmost one (the backdrop, a rule running to the edge); 0 when
    /// every column is the same.
    /// </summary>
    [[nodiscard]] conjure::u32 content_width(const conjure::core::image &image);

    /// <summary>
    /// The reference files under 'folder' (golden_reference_root()-relative, generic separators, sorted), so a case can
    /// require that it compared every reference its folder holds and no other.
    /// </summary>
    [[nodiscard]] std::vector<std::string> reference_files(const std::filesystem::path &folder);
}
