#include "conjure/testing/ui_golden.h"

#include "conjure/core/platform_detect.h"
#include "conjure/core/vfs/native_file_system.h"

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    #include "conjure/renderer/jpeg_xl.h"
    #include "conjure/renderer/texture_asset.h"
#endif

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <format>
#include <fstream>
#include <span>
#include <system_error>
#include <vector>

namespace conjure::testing {

    namespace {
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
    }

    ui_golden_comparison compare_ui_images(
      const core::image &reference,
      const core::image &actual,
      const ui_golden_limits &limits,
      bool checkAlpha
    ) {
        ui_golden_comparison verdict = {};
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
        u64 alphaSum = 0;
        for (usize pixel = 0; pixel < pixelCount && !verdict.identical; ++pixel) {
            const usize offset = pixel * core::image::BYTES_PER_PIXEL;
            i32 largest = 0;
            for (usize channel = 0; channel < core::image::BYTES_PER_PIXEL; ++channel) {
                const i32 delta = std::abs(
                  static_cast<i32>(std::to_integer<u8>(expected[offset + channel])) -
                  static_cast<i32>(std::to_integer<u8>(observed[offset + channel]))
                );
                largest = std::max(largest, delta);
                if (channel < 3) {
                    colourSum += static_cast<u64>(delta);
                } else {
                    alphaSum += static_cast<u64>(delta);
                }
            }
            if (largest > static_cast<i32>(limits.channelTolerance)) {
                mismatched[pixel] = 1;
                ++verdict.mismatchedPixels;
            }
        }
        if (pixelCount > 0) {
            verdict.meanAbsoluteError =
              static_cast<f32>(static_cast<f64>(colourSum) / static_cast<f64>(pixelCount * 3));
            verdict.alphaMeanAbsoluteError =
              static_cast<f32>(static_cast<f64>(alphaSum) / static_cast<f64>(pixelCount));
        }
        if (verdict.mismatchedPixels > 0) {
            verdict.largestCluster = largest_cluster(mismatched, reference.width(), reference.height());
        }
        verdict.passed = verdict.mismatchedPixels <= limits.maxMismatchedPixels &&
          verdict.largestCluster <= limits.maxCluster && verdict.meanAbsoluteError <= limits.maxMeanAbsoluteError &&
          (!checkAlpha || verdict.alphaMeanAbsoluteError <= limits.maxMeanAbsoluteError);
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
        if (checkAlpha) {
            verdict.message += std::format(
              ", mean alpha error {:.3f} (limit {:.3f})",
              verdict.alphaMeanAbsoluteError,
              limits.maxMeanAbsoluteError
            );
        }
        return verdict;
    }

    core::result<core::image> load_golden_jxl(
      const std::filesystem::path &path,
      core::jobs::job_system *jobs,
      core::error_code wrongFormat
    ) {
        CONJURE_TRY_ASSIGN(const std::vector<std::byte> bytes, read_file_bytes(path));
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        if (!renderer::is_jpeg_xl(bytes)) {
            return core::make_error(wrongFormat, "{} is not a JPEG XL file", path.string());
        }
        CONJURE_TRY_ASSIGN(
          const renderer::texture_asset decoded,
          renderer::texture_asset::decode(bytes, renderer::texture_colour_space::SRGB, false, jobs)
        );
        // decode() builds an RGBA8 texture: mip 0's rows are packed as core::image keeps them.
        const renderer::texture_mip &top = decoded.mips().front();
        core::image image(top.width, top.height);
        if (top.pixels.size() != image.pixels().size()) {
            return core::make_error(
              core::error_code::PARSE_FAILURE,
              "{} decoded to {} bytes for {}x{} pixels, not RGBA8",
              path.string(),
              top.pixels.size(),
              top.width,
              top.height
            );
        }
        std::copy(top.pixels.begin(), top.pixels.end(), image.pixels().begin());
        return image;
#else
        CONJURE_UNUSED(jobs);
        CONJURE_UNUSED(wrongFormat);
        return core::make_error(
          core::error_code::UNSUPPORTED,
          "{} ({} bytes): JPEG XL is read by the renderer module, which this build leaves out",
          path.string(),
          bytes.size()
        );
#endif
    }

    core::result<void> save_golden_jxl(
      const core::image &image,
      const std::filesystem::path &path,
      core::jobs::job_system *jobs
    ) {
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        renderer::jpeg_xl_encode_options encoding = {};
        encoding.lossless = true;
        encoding.effort = GOLDEN_JXL_EFFORT;
        encoding.colourSpace = renderer::texture_colour_space::SRGB;
        CONJURE_TRY_ASSIGN(const std::vector<std::byte> encoded, renderer::encode_jpeg_xl(image, encoding, jobs));
        return core::vfs::write_native_file_atomic(path, encoded);
#else
        CONJURE_UNUSED(image);
        CONJURE_UNUSED(jobs);
        return core::make_error(
          core::error_code::UNSUPPORTED,
          "{}: JPEG XL is written by the renderer module, which this build leaves out",
          path.string()
        );
#endif
    }
}
