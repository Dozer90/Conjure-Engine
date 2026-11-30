#include "conjure/testing/doctest.h"

#include "conjure/testing/golden_image.h"
#include "conjure/testing/log_category.h"
#include "conjure/testing/test_environment.h"

#include "kit/golden/kit_golden.h"

#include "editor/kit/typography.h"

#include "conjure/core/log.h"
#include "conjure/editor/theme_library.h"
#include "conjure/editor/user_settings.h"

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    #include "conjure/renderer/jpeg_xl.h"
    #include "conjure/renderer/texture_asset.h"
#endif

#include <imgui.h>

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <format>
#include <fstream>
#include <span>
#include <system_error>
#include <vector>

using namespace conjure;
using namespace conjure::editor;

namespace kit_test {

    namespace {
        /// <summary>
        /// A rectangle of whole pixels: [left, right) x [top, bottom).
        /// </summary>
        struct pixel_box {
            u32 left = 0;
            u32 top = 0;
            u32 right = 0;
            u32 bottom = 0;

            [[nodiscard]] bool empty() const noexcept {
                return right <= left || bottom <= top;
            }
        };

        /// <summary>
        /// 'area' rounded outwards to whole pixels and clamped to a width x height image; empty when the area is (or is
        /// not finite) or lies off the image.
        /// </summary>
        [[nodiscard]] pixel_box pixels_of(const kit::rect &area, u32 width, u32 height) noexcept {
            if (area.empty()) {
                return {};
            }
            const auto clamped = [](f32 value, u32 limit) {
                return static_cast<u32>(std::clamp(value, 0.0f, static_cast<f32>(limit)));
            };
            return pixel_box{
              clamped(std::floor(area.min.x), width),
              clamped(std::floor(area.min.y), height),
              clamped(std::ceil(area.max.x), width),
              clamped(std::ceil(area.max.y), height),
            };
        }

        /// <summary>
        /// Fills a box of an image with one colour.
        /// </summary>
        void fill_box(core::image &image, const pixel_box &box, const core::rgba8 &colour) noexcept {
            for (u32 y = box.top; y < box.bottom; ++y) {
                for (u32 x = box.left; x < box.right; ++x) {
                    image.set_pixel(x, y, colour);
                }
            }
        }

        /// <summary>
        /// The atlas coordinates of the baked anti-aliased lines (ImGui's PackIdLines rectangle), which shapes sample
        /// like the white pixel; an empty rectangle when the atlas has none.
        /// </summary>
        [[nodiscard]] ImVec4 baked_lines_of(const ImFontAtlas &atlas) noexcept {
            if (atlas.PackIdLines < 0) {
                return ImVec4(1.0f, 1.0f, 0.0f, 0.0f);
            }
            const ImFontAtlasCustomRect &lines = atlas.CustomRects[atlas.PackIdLines];
            return ImVec4(
              static_cast<f32>(lines.X) * atlas.TexUvScale.x,
              static_cast<f32>(lines.Y) * atlas.TexUvScale.y,
              static_cast<f32>(lines.X + lines.Width) * atlas.TexUvScale.x,
              static_cast<f32>(lines.Y + lines.Height) * atlas.TexUvScale.y
            );
        }

        /// <summary>
        /// True when a vertex samples a glyph: it is drawn (alpha above 0) and its coordinate is neither the atlas's
        /// white pixel nor inside its baked lines.
        /// </summary>
        [[nodiscard]] bool samples_glyph(const ImDrawVert &vertex, const ImVec2 &white, const ImVec4 &lines) noexcept {
            if (((vertex.col >> IM_COL32_A_SHIFT) & 0xFFu) == 0) {
                return false;
            }
            const bool onWhite = vertex.uv.x == white.x && vertex.uv.y == white.y;
            const bool onLines = vertex.uv.x >= lines.x && vertex.uv.x <= lines.z && vertex.uv.y >= lines.y &&
              vertex.uv.y <= lines.w;
            return !onWhite && !onLines;
        }

        /// <summary>
        /// The largest 8-connected cluster of set cells in a width x height mask (row by row); 0 when none is set.
        /// The mask is cleared on the way.
        /// </summary>
        [[nodiscard]] u32 largest_cluster(std::vector<u8> &mask, u32 width, u32 height) {
            u32 largest = 0;
            std::vector<usize> pending = {};
            for (usize start = 0; start < mask.size(); ++start) {
                if (mask[start] == 0) {
                    continue;
                }
                u32 size = 0;
                mask[start] = 0;
                pending.push_back(start);
                while (!pending.empty()) {
                    const usize cell = pending.back();
                    pending.pop_back();
                    ++size;
                    const i64 x = static_cast<i64>(cell % width);
                    const i64 y = static_cast<i64>(cell / width);
                    for (i64 dy = -1; dy <= 1; ++dy) {
                        for (i64 dx = -1; dx <= 1; ++dx) {
                            const i64 nx = x + dx;
                            const i64 ny = y + dy;
                            if (nx < 0 || ny < 0 || nx >= static_cast<i64>(width) || ny >= static_cast<i64>(height)) {
                                continue;
                            }
                            const usize next = static_cast<usize>(ny) * width + static_cast<usize>(nx);
                            if (mask[next] != 0) {
                                mask[next] = 0;
                                pending.push_back(next);
                            }
                        }
                    }
                }
                largest = std::max(largest, size);
            }
            return largest;
        }

        /// <summary>
        /// Saves a failure image as PNG, creating its folder; false (and the reason added to 'message') when it failed.
        /// </summary>
        bool save_golden_image(const core::image &image, const std::filesystem::path &path, std::string &message) {
            std::error_code failure = {};
            std::filesystem::create_directories(path.parent_path(), failure);
            if (failure) {
                message += std::format(" (could not create {}: {})", path.parent_path().string(), failure.message());
                return false;
            }
            const core::result<void> saved = image.save_png(path);
            if (!saved.has_value()) {
                message += std::format(" (could not write {}: {})", path.string(), saved.get_error().to_string());
                return false;
            }
            return true;
        }

        /// <summary>
        /// Update mode: writes 'actual' as the reference of 'files', with a WARN; the check passes once it is written.
        /// </summary>
        void write_reference(
          golden_check &check,
          const golden_files &files,
          const core::image &actual,
          std::string_view why,
          core::jobs::job_system *jobs
        ) {
            check.message = std::format(
              "golden reference {} {}: written from the actual image",
              files.reference.string(),
              why
            );
            const core::result<void> saved = save_jpeg_xl(actual, files.reference, jobs);
            if (!saved.has_value()) {
                check.message += std::format(" (could not write it: {})", saved.get_error().to_string());
            }
            check.referenceWritten = saved.has_value();
            check.passed = check.referenceWritten;
            CONJURE_LOG_WARN(testing::LOG_TESTING, "{}", check.message);
        }

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        /// <summary>
        /// The bytes of a file: NOT_FOUND when it does not exist, IO_FAILURE when it cannot be read.
        /// </summary>
        [[nodiscard]] core::result<std::vector<std::byte>> read_file_bytes(const std::filesystem::path &path) {
            std::error_code failure = {};
            if (!std::filesystem::is_regular_file(path, failure)) {
                return core::make_error(core::error_code::NOT_FOUND, "{} does not exist", path.string());
            }
            const std::uintmax_t size = std::filesystem::file_size(path, failure);
            std::ifstream stream(path, std::ios::binary);
            if (failure || !stream.is_open()) {
                return core::make_error(core::error_code::IO_FAILURE, "{} cannot be opened", path.string());
            }
            std::vector<std::byte> bytes(static_cast<usize>(size));
            stream.read(reinterpret_cast<char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
            if (!stream) {
                return core::make_error(core::error_code::IO_FAILURE, "{} cannot be read", path.string());
            }
            return bytes;
        }
#endif
    }


    /*===========================================================================*/
    /*===========================================================================*/
    // Themes

    void show_builtin_theme(
      editor_test::headless_editor &editor,
      kit::kit_context &kit,
      std::string_view theme,
      f32 scale,
      const std::filesystem::path &fonts
    ) {
        editor.context().user_settings().activeTheme = std::string(theme);
        editor.context().sync_themes();
        const editor::theme &active = editor.context().themes().active();
        REQUIRE(active.name == theme);
        const std::array<std::filesystem::path, 1> folders = {fonts};
        kit.apply_theme(active, scale);
        CONJURE_REQUIRE_OK(kit.type().try_rebuild(active, scale, folders));
        REQUIRE(kit.type().built());
        REQUIRE_FALSE(kit.type().report().fellBack);
        REQUIRE(kit.type().report().chromeFont);
        kit.set_metrics(nullptr);
    }


    /*===========================================================================*/
    /*===========================================================================*/
    // Capture

    frame_capture capture_frame(const theme_colour &backdrop) {
        const ImDrawData *drawData = ImGui::GetDrawData();
        REQUIRE(drawData != nullptr);
        REQUIRE(drawData->Valid);
        ImFontAtlas &atlas = *ImGui::GetIO().Fonts;
        unsigned char *atlasPixels = nullptr;
        int atlasWidth = 0;
        int atlasHeight = 0;
        atlas.GetTexDataAsRGBA32(&atlasPixels, &atlasWidth, &atlasHeight);
        REQUIRE(atlasPixels != nullptr);

        const u32 width = static_cast<u32>(drawData->DisplaySize.x * drawData->FramebufferScale.x);
        const u32 height = static_cast<u32>(drawData->DisplaySize.y * drawData->FramebufferScale.y);
        testing::soft_raster raster(width, height);
        raster.add_texture(testing::raster_texture{
          static_cast<u64>(atlas.TexID),
          static_cast<u32>(atlasWidth),
          static_cast<u32>(atlasHeight),
          atlasPixels
        });
        raster.clear(core::rgba8{backdrop.r, backdrop.g, backdrop.b, 255});
        frame_capture capture = {};
        capture.stats = raster.draw(*drawData);
        capture.image = raster.to_image();
        return capture;
    }

    core::image crop(const core::image &source, const kit::rect &area) {
        const pixel_box box = pixels_of(area, source.width(), source.height());
        if (box.empty()) {
            return core::image();
        }
        core::image cropped(box.right - box.left, box.bottom - box.top);
        const usize rowBytes = static_cast<usize>(cropped.width()) * core::image::BYTES_PER_PIXEL;
        const std::span<const std::byte> from = source.pixels();
        const std::span<std::byte> to = cropped.pixels();
        for (u32 row = 0; row < cropped.height(); ++row) {
            const usize sourceOffset =
              (static_cast<usize>(box.top + row) * source.width() + box.left) * core::image::BYTES_PER_PIXEL;
            std::memcpy(to.data() + static_cast<usize>(row) * rowBytes, from.data() + sourceOffset, rowBytes);
        }
        return cropped;
    }

    void mask_area(core::image &image, const kit::rect &area) {
        const pixel_box box = pixels_of(area, image.width(), image.height());
        constexpr u32 BAND = MASK_PERIOD / 2;
        for (u32 y = box.top; y < box.bottom; ++y) {
            for (u32 x = box.left; x < box.right; ++x) {
                const bool light = ((x + y) / BAND) % 2 == 0;
                image.set_pixel(x, y, light ? MASK_LIGHT : MASK_DARK);
            }
        }
    }

    core::image text_mask(u32 width, u32 height) {
        core::image mask(width, height);
        mask.fill(TEXT_MASK_OFF);
        const ImDrawData *drawData = ImGui::GetDrawData();
        REQUIRE(drawData != nullptr);
        const ImFontAtlas &atlas = *ImGui::GetIO().Fonts;
        const ImVec2 white = atlas.TexUvWhitePixel;
        const ImVec4 lines = baked_lines_of(atlas);
        const ImVec2 origin = drawData->DisplayPos;
        const ImVec2 scale = drawData->FramebufferScale;
        const auto to_target = [&](f32 x, f32 y) {
            return math::vec2((x - origin.x) * scale.x, (y - origin.y) * scale.y);
        };
        for (const ImDrawList *list : drawData->CmdLists) {
            for (const ImDrawCmd &command : list->CmdBuffer) {
                if (command.UserCallback != nullptr || command.GetTexID() != atlas.TexID) {
                    continue;
                }
                const kit::rect clip{
                  to_target(command.ClipRect.x, command.ClipRect.y),
                  to_target(command.ClipRect.z, command.ClipRect.w),
                };
                for (u32 element = 0; element + 2 < command.ElemCount; element += 3) {
                    kit::rect glyph{math::vec2(FLT_MAX, FLT_MAX), math::vec2(-FLT_MAX, -FLT_MAX)};
                    bool sampled = true;
                    for (u32 corner = 0; corner < 3; ++corner) {
                        const ImDrawIdx index = list->IdxBuffer[static_cast<int>(command.IdxOffset + element + corner)];
                        const ImDrawVert &vertex = list->VtxBuffer[static_cast<int>(command.VtxOffset + index)];
                        sampled = sampled && samples_glyph(vertex, white, lines);
                        const math::vec2 at = to_target(vertex.pos.x, vertex.pos.y);
                        glyph.min = math::vec2(std::min(glyph.min.x, at.x), std::min(glyph.min.y, at.y));
                        glyph.max = math::vec2(std::max(glyph.max.x, at.x), std::max(glyph.max.y, at.y));
                    }
                    if (!sampled) {
                        continue;
                    }
                    const kit::rect shown{
                      math::vec2(std::max(glyph.min.x, clip.min.x), std::max(glyph.min.y, clip.min.y)),
                      math::vec2(std::min(glyph.max.x, clip.max.x), std::min(glyph.max.y, clip.max.y)),
                    };
                    fill_box(mask, pixels_of(shown, width, height), TEXT_MASK_ON);
                }
            }
        }
        return mask;
    }

    void add_to_text_mask(core::image &textMask, const kit::rect &area) {
        fill_box(textMask, pixels_of(area, textMask.width(), textMask.height()), TEXT_MASK_ON);
    }


    /*===========================================================================*/
    /*===========================================================================*/
    // References

    core::result<core::image> load_jpeg_xl(const std::filesystem::path &path, core::jobs::job_system *jobs) {
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        CONJURE_TRY_ASSIGN(const std::vector<std::byte> bytes, read_file_bytes(path));
        // A PNG would decode just as well: the signature keeps the folder to the repository's image standard.
        if (!renderer::is_jpeg_xl(bytes)) {
            return core::make_error(core::error_code::INVALID_ARGUMENT, "{} is not a JPEG XL file", path.string());
        }
        // SRGB: the file is tagged sRGB, so the decoder hands its samples over untouched.
        CONJURE_TRY_ASSIGN(
          const renderer::texture_asset decoded,
          renderer::texture_asset::decode(bytes, renderer::texture_colour_space::SRGB, false, jobs)
        );
        // decode() builds an RGBA8 texture: mip 0's rows are packed as core::image keeps them.
        const renderer::texture_mip &top = decoded.mips().front();
        core::image image(top.width, top.height);
        REQUIRE(top.pixels.size() == image.pixels().size());
        std::copy(top.pixels.begin(), top.pixels.end(), image.pixels().begin());
        return image;
#else
        (void) jobs;
        return core::make_error(
          core::error_code::UNSUPPORTED,
          "{}: JPEG XL is read by the renderer module, which this build leaves out",
          path.string()
        );
#endif
    }

    core::result<void> save_jpeg_xl(
      const core::image &image,
      const std::filesystem::path &path,
      core::jobs::job_system *jobs
    ) {
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        renderer::jpeg_xl_encode_options options = {};
        options.lossless = true;
        options.effort = REFERENCE_EFFORT;
        options.colourSpace = renderer::texture_colour_space::SRGB;
        CONJURE_TRY_ASSIGN(const std::vector<std::byte> encoded, renderer::encode_jpeg_xl(image, options, jobs));

        std::error_code failure = {};
        std::filesystem::create_directories(path.parent_path(), failure);
        if (failure) {
            return core::make_error(
              core::error_code::IO_FAILURE,
              "could not create {}: {}",
              path.parent_path().string(),
              failure.message()
            );
        }
        std::ofstream stream(path, std::ios::binary | std::ios::trunc);
        stream.write(reinterpret_cast<const char *>(encoded.data()), static_cast<std::streamsize>(encoded.size()));
        stream.flush();
        if (!stream) {
            return core::make_error(core::error_code::IO_FAILURE, "could not write {}", path.string());
        }
        return core::result<void>::success();
#else
        (void) image;
        (void) jobs;
        return core::make_error(
          core::error_code::UNSUPPORTED,
          "{}: JPEG XL is written by the renderer module, which this build leaves out",
          path.string()
        );
#endif
    }

    std::filesystem::path golden_reference_root() {
        return std::filesystem::path(CONJURE_EDITOR_TEST_DATA_DIR) / "kit_golden";
    }

    std::filesystem::path mockup_render_of(const golden_theme &theme) {
        return std::filesystem::path(CONJURE_EDITOR_MOCKUP_DIR) / std::format("{}.jxl", theme.mockup);
    }

    std::filesystem::path golden_output_root() {
        return testing::environment().outputRoot / "kit_golden";
    }

    std::string golden_variant(std::string_view themeFile, f32 scale) {
        return std::format("{}_{}", themeFile, std::lround(scale * 100.0f));
    }

    kit_comparison compare_kit_images(
      const core::image &reference,
      const core::image &actual,
      const kit_limits &limits
    ) {
        kit_comparison verdict = {};
        if (reference.width() != actual.width() || reference.height() != actual.height()) {
            verdict.dimensionMismatch = true;
            verdict.message = std::format(
              "fail: the reference is {}x{}, the actual image {}x{}",
              reference.width(),
              reference.height(),
              actual.width(),
              actual.height()
            );
            return verdict;
        }
        const std::span<const std::byte> expected = reference.pixels();
        const std::span<const std::byte> observed = actual.pixels();
        verdict.identical = std::equal(expected.begin(), expected.end(), observed.begin(), observed.end());
        const usize pixelCount = expected.size() / core::image::BYTES_PER_PIXEL;
        std::vector<u8> mismatched(verdict.identical ? 0 : pixelCount, 0);
        u64 colourSum = 0;
        for (usize pixel = 0; pixel < pixelCount && !verdict.identical; ++pixel) {
            const usize offset = pixel * core::image::BYTES_PER_PIXEL;
            i32 largest = 0;
            for (usize channel = 0; channel < core::image::BYTES_PER_PIXEL; ++channel) {
                const i32 delta = std::abs(
                  static_cast<i32>(std::to_integer<u8>(expected[offset + channel])) -
                  static_cast<i32>(std::to_integer<u8>(observed[offset + channel]))
                );
                largest = std::max(largest, delta);
                // Alpha is opaque in both: the error is the colour's.
                colourSum += channel < 3 ? static_cast<u64>(delta) : 0;
            }
            if (largest > static_cast<i32>(limits.channelTolerance)) {
                mismatched[pixel] = 1;
                ++verdict.mismatchedPixels;
            }
        }
        if (pixelCount > 0) {
            verdict.meanAbsoluteError =
              static_cast<f32>(static_cast<f64>(colourSum) / static_cast<f64>(pixelCount * 3));
        }
        if (verdict.mismatchedPixels > 0) {
            verdict.largestCluster = largest_cluster(mismatched, reference.width(), reference.height());
        }
        verdict.passed = verdict.mismatchedPixels <= limits.maxMismatchedPixels &&
          verdict.largestCluster <= limits.maxCluster && verdict.meanAbsoluteError <= limits.maxMeanAbsoluteError;
        verdict.message = std::format(
          "{}: {} of {} pixels differ by more than {}/255 (limit {}), the largest cluster of them {} (limit {}), mean "
          "absolute error {:.3f} over the colour channels (limit {:.3f})",
          verdict.passed ? "pass" : "fail",
          verdict.mismatchedPixels,
          pixelCount,
          limits.channelTolerance,
          limits.maxMismatchedPixels,
          verdict.largestCluster,
          limits.maxCluster,
          verdict.meanAbsoluteError,
          limits.maxMeanAbsoluteError
        );
        return verdict;
    }

    golden_files golden_files_of(std::string_view name, std::string_view variant) {
        golden_files files = {};
        files.reference = golden_reference_root() / std::filesystem::path(name) / std::format("{}.jxl", variant);
        files.output = golden_output_root() / std::filesystem::path(name) / std::filesystem::path(variant);
        return files;
    }

    golden_check check_golden_files(
      const golden_files &files,
      const core::image &actual,
      bool update,
      core::jobs::job_system *jobs
    ) {
        golden_check check = {};
        // An earlier run's failure images would read as this run's.
        std::error_code ignored = {};
        std::filesystem::remove(files.output / "actual.png", ignored);
        std::filesystem::remove(files.output / "diff.png", ignored);

        const core::result<core::image> reference = load_jpeg_xl(files.reference, jobs);
        if (!reference.has_value()) {
            const bool missing = reference.get_error().is(core::error_code::NOT_FOUND);
            const std::string why = missing ? std::string("was missing") :
              std::format("was unreadable ({})", reference.get_error().to_string());
            if (update) {
                write_reference(check, files, actual, why, jobs);
                return check;
            }
            check.message = std::format(
              "golden reference {} {}{}",
              files.reference.string(),
              why,
              missing ? " (run with --conjure-update-golden to create it)" : ""
            );
            check.actualPath = files.output / "actual.png";
            (void) save_golden_image(actual, check.actualPath, check.message);
            return check;
        }

        check.comparison = compare_kit_images(reference.value(), actual);
        if (update && !check.comparison.identical) {
            // Any difference, one the limits pass included: the reference shows what the kit draws now.
            write_reference(check, files, actual, std::format("was out of date ({})", check.comparison.message), jobs);
            return check;
        }
        check.passed = check.comparison.passed;
        check.message = std::format("golden {}: {}", files.reference.string(), check.comparison.message);
        if (check.passed) {
            return check;
        }
        check.actualPath = files.output / "actual.png";
        (void) save_golden_image(actual, check.actualPath, check.message);
        if (!check.comparison.dimensionMismatch) {
            check.diffPath = files.output / "diff.png";
            (void) save_golden_image(
              testing::golden_image::make_diff(reference.value(), actual),
              check.diffPath,
              check.message
            );
        }
        return check;
    }

    golden_check check_golden(
      std::string_view name,
      std::string_view variant,
      const core::image &actual,
      core::jobs::job_system *jobs
    ) {
        return check_golden_files(golden_files_of(name, variant), actual, testing::environment().updateGoldens, jobs);
    }

    u32 content_width(const core::image &image) {
        if (image.is_empty()) {
            return 0;
        }
        const u32 last = image.width() - 1;
        for (u32 x = last; x > 0; --x) {
            for (u32 y = 0; y < image.height(); ++y) {
                if (image.pixel(x - 1, y) != image.pixel(last, y)) {
                    return x;
                }
            }
        }
        return 0;
    }

    std::vector<std::string> reference_files(const std::filesystem::path &folder) {
        std::vector<std::string> files = {};
        const std::filesystem::path root = golden_reference_root();
        std::error_code failure = {};
        if (!std::filesystem::is_directory(root / folder, failure)) {
            return files;
        }
        std::filesystem::recursive_directory_iterator walker(root / folder, failure);
        const std::filesystem::recursive_directory_iterator end = {};
        for (; !failure && walker != end; walker.increment(failure)) {
            if (walker->is_regular_file(failure)) {
                files.push_back(walker->path().lexically_relative(root).generic_string());
            }
        }
        REQUIRE_MESSAGE(!failure, failure.message());
        std::sort(files.begin(), files.end());
        return files;
    }
}
