#include "conjure/testing/golden_image.h"

#include "conjure/testing/headless_engine.h"
#include "conjure/testing/log_category.h"
#include "conjure/testing/test_environment.h"

#include "conjure/core/error.h"
#include "conjure/core/log.h"
#include "conjure/core/platform_detect.h"
#include "conjure/core/vfs/native_file_system.h"
#include "conjure/engine/engine_config.h"
#include "conjure/engine/project.h"
#include "conjure/rhi/backend.h"
#include "conjure/rhi/device.h"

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
#include <memory>
#include <span>
#include <system_error>
#include <vector>

using namespace conjure;
using namespace conjure::testing;

/*===========================================================================*/
/*===========================================================================*/
// Helpers

namespace {
    constexpr u32 DIFF_AMPLIFICATION = 8;

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    // The JPEG XL effort of every lossless reference the repository keeps: the one the editor kit goldens write
    // (tests/editor/kit/golden/kit_golden.h REFERENCE_EFFORT). The pixels are the same at any effort.
    constexpr u32 REFERENCE_EFFORT = 7;

    // The capacity of the message render_headless keeps across its fixture (see render_with); a longer message is
    // kept too, at the cost of one reallocation that frees as many blocks as it allocates.
    constexpr usize KEPT_MESSAGE_CAPACITY = 1024;
#endif

    constexpr std::string_view D3D12_BACKEND_NAME = "d3d12";
    constexpr std::string_view VULKAN_BACKEND_NAME = "vulkan";

    /// <summary>
    /// The software backend a golden backend name renders on; INVALID_ARGUMENT for any name but "d3d12" and
    /// "vulkan", the "null" of the comparison-only options included.
    /// </summary>
    [[nodiscard]] core::result<software_device_backend> software_backend_named(std::string_view name) {
        if (name == D3D12_BACKEND_NAME) {
            return software_device_backend::D3D12;
        }
        if (name == VULKAN_BACKEND_NAME) {
            return software_device_backend::VULKAN;
        }
        return core::make_error(
          core::error_code::INVALID_ARGUMENT,
          "golden_options::backendName '{}' cannot render: name \"{}\" or \"{}\"",
          name,
          D3D12_BACKEND_NAME,
          VULKAN_BACKEND_NAME
        );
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

    /// <summary>
    /// Reads a JPEG XL reference as the editor kit goldens do (tests/editor/kit/golden/kit_golden.cpp): the file
    /// must carry the JPEG XL signature (a PNG renamed .jxl is refused, so the folder keeps to the repository's
    /// image standard), decodes tagged sRGB without conversion, and mip 0 is the image. NOT_FOUND for a missing
    /// file; UNSUPPORTED for an existing one in a build without the renderer module.
    /// </summary>
    [[nodiscard]] core::result<core::image> load_jpeg_xl(const std::filesystem::path &path) {
        CONJURE_TRY_ASSIGN(const std::vector<std::byte> bytes, read_file_bytes(path));
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        if (!renderer::is_jpeg_xl(bytes)) {
            return core::make_error(core::error_code::PARSE_FAILURE, "{} is not a JPEG XL file", path.string());
        }
        CONJURE_TRY_ASSIGN(
          const renderer::texture_asset decoded,
          renderer::texture_asset::decode(bytes, renderer::texture_colour_space::SRGB, false, nullptr)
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
        return core::make_error(
          core::error_code::UNSUPPORTED,
          "{} ({} bytes): JPEG XL is read by the renderer module, which this build leaves out",
          path.string(),
          bytes.size()
        );
#endif
    }

    /// <summary>
    /// Writes 'image' as a lossless JPEG XL reference tagged sRGB, replacing the file in one step and creating its
    /// folder; UNSUPPORTED in a build without the renderer module.
    /// </summary>
    [[nodiscard]] core::result<void> save_jpeg_xl(const core::image &image, const std::filesystem::path &path) {
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        renderer::jpeg_xl_encode_options encoding = {};
        encoding.lossless = true;
        encoding.effort = REFERENCE_EFFORT;
        encoding.colourSpace = renderer::texture_colour_space::SRGB;
        CONJURE_TRY_ASSIGN(const std::vector<std::byte> encoded, renderer::encode_jpeg_xl(image, encoding, nullptr));
        return core::vfs::write_native_file_atomic(path, encoded);
#else
        CONJURE_UNUSED(image);
        return core::make_error(
          core::error_code::UNSUPPORTED,
          "{}: JPEG XL is written by the renderer module, which this build leaves out",
          path.string()
        );
#endif
    }

    /// <summary>
    /// Reads a reference in its format: PNG through core::image, JPEG XL through the renderer module.
    /// </summary>
    [[nodiscard]] core::result<core::image> load_reference(
      const std::filesystem::path &path,
      golden_reference_format format
    ) {
        if (format == golden_reference_format::PNG) {
            return core::image::load_file(path);
        }
        return load_jpeg_xl(path);
    }

    /// <summary>
    /// Saves an image as PNG, creating the directory; a failure is reported in the result message, never thrown.
    /// True when the file was written (most callers only need the message).
    /// </summary>
    bool save_image(const core::image &source, const std::filesystem::path &path, std::string &message) {
        std::error_code failure = {};
        std::filesystem::create_directories(path.parent_path(), failure);
        if (failure) {
            message += std::format(" (could not create {}: {})", path.parent_path().string(), failure.message());
            return false;
        }
        const core::result<void> saved = source.save_png(path);
        if (!saved.has_value()) {
            message += std::format(" (could not write {}: {})", path.string(), saved.get_error().to_string());
            return false;
        }
        return true;
    }

    /// <summary>
    /// Saves a reference in its format; like save_image, a failure is appended to the message and false returned.
    /// </summary>
    bool save_reference(
      const core::image &source,
      const std::filesystem::path &path,
      golden_reference_format format,
      std::string &message
    ) {
        if (format == golden_reference_format::PNG) {
            return save_image(source, path, message);
        }
        const core::result<void> saved = save_jpeg_xl(source, path);
        if (!saved.has_value()) {
            message += std::format(" (could not write {}: {})", path.string(), saved.get_error().to_string());
            return false;
        }
        return true;
    }

    /// <summary>
    /// Update mode (--conjure-update-golden): the actual image becomes the reference, in the reference's format,
    /// and the verdict passes with a WARN when the write succeeds. 'reason' says what was wrong with the old
    /// reference.
    /// </summary>
    void rewrite_reference(
      golden_result &verdict,
      std::string_view sceneName,
      const core::image &actual,
      const golden_options &options,
      std::string_view reason
    ) {
        verdict.message = std::format(
          "golden '{}': reference {} {} and has been written from the actual image",
          sceneName,
          verdict.referencePath.string(),
          reason
        );
        // An existing file says nothing about this write, so the save's own outcome decides.
        verdict.referenceWritten =
          save_reference(actual, verdict.referencePath, options.referenceFormat, verdict.message);
        verdict.passed = verdict.referenceWritten;
        CONJURE_LOG_WARN(LOG_TESTING, "{}", verdict.message);
    }

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    /// <summary>
    /// Runs the scene in 'engine' and copies the picture into 'picture' or the failure into 'failure', by copy
    /// assignment into storage allocated before the fixture: a result built inside the fixture's memory window
    /// and returned past it would read as a leak, while a copy into existing storage allocates nothing (or, for a
    /// message longer than the kept capacity, frees one block for the one it allocates). True on success.
    /// </summary>
    [[nodiscard]] bool render_with(
      headless_engine &engine,
      const std::string &scenePathOrUuid,
      u32 settleFrames,
      core::image &picture,
      core::error &failure
    ) {
        const core::result<scene::scene_id> loaded = engine.load_scene(scenePathOrUuid);
        if (!loaded.has_value()) {
            failure = loaded.get_error();
            return false;
        }
        engine.step_frames(settleFrames);
        const core::result<core::image> readBack = engine.read_back_offscreen();
        if (!readBack.has_value()) {
            failure = readBack.get_error();
            return false;
        }
        if (readBack->width() != picture.width() || readBack->height() != picture.height()) {
            const core::error otherSize(
              core::error_code::INVALID_STATE,
              "render_headless: the off-screen target read back at another size than the one asked for"
            );
            failure = otherSize;
            return false;
        }
        const std::span<const std::byte> source = readBack->pixels();
        std::copy(source.begin(), source.end(), picture.pixels().begin());
        return true;
    }
#endif

    [[nodiscard]] u8 channel_delta(std::byte a, std::byte b) noexcept {
        const i32 difference = static_cast<i32>(std::to_integer<u8>(a)) - static_cast<i32>(std::to_integer<u8>(b));
        return static_cast<u8>(std::abs(difference));
    }
}


/*===========================================================================*/
/*===========================================================================*/
// Rendering

core::result<core::image> golden_image::render_offscreen(
  const std::filesystem::path &scenePath,
  const golden_options &options
) {
    if (!environment().goldenEnabled) {
        return core::make_error(
          core::error_code::UNSUPPORTED,
          "golden images are disabled in this build (configure with CONJURE_TEST_GOLDEN_IMAGES=ON)"
        );
    }
    return render_headless(scenePath, options);
}

core::result<core::image> golden_image::render_headless(
  const std::filesystem::path &scenePath,
  const golden_options &options
) {
    if (options.width == 0 || options.height == 0) {
        return core::make_error(core::error_code::INVALID_ARGUMENT, "golden_options: a zero render size");
    }
    if (options.width > engine::MAX_OFFSCREEN_EXTENT || options.height > engine::MAX_OFFSCREEN_EXTENT) {
        return core::make_error(
          core::error_code::INVALID_ARGUMENT,
          "golden_options: {}x{} exceeds the largest off-screen side of {}",
          options.width,
          options.height,
          engine::MAX_OFFSCREEN_EXTENT
        );
    }
    CONJURE_TRY_ASSIGN(const software_device_backend backend, software_backend_named(options.backendName));
    if (options.projectDirectory.empty() && !scenePath.is_absolute()) {
        return core::make_error(
          core::error_code::INVALID_ARGUMENT,
          "golden_image::render_headless('{}'): without a projectDirectory the scene path must be absolute",
          scenePath.generic_string()
        );
    }
    // The fixture fails its case when the project does not load; loading it here first returns that error to the
    // caller instead. The probe's project is gone before the fixture starts.
    if (!options.projectDirectory.empty()) {
        const core::result<engine::project> project = engine::project::load(options.projectDirectory);
        if (!project.has_value()) {
            return project.get_error();
        }
    }

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    const rhi::graphics_backend graphicsBackend = backend == software_device_backend::D3D12
      ? rhi::graphics_backend::D3D12
      : rhi::graphics_backend::VULKAN;
    if (!rhi::is_backend_compiled(graphicsBackend)) {
        return core::make_error(
          core::error_code::UNSUPPORTED,
          "golden_image::render_headless: backendName '{}' needs the {} rhi backend, which is not compiled into "
          "this build",
          options.backendName,
          rhi::to_string(graphicsBackend)
        );
    }
    // The fixture fails its case when the device cannot be created; asking for the adapter first turns a host
    // without one into an answer the caller can check. The probe's device is gone before the fixture starts.
    {
        rhi::device_desc probeDesc = {};
        probeDesc.backend = graphicsBackend;
        probeDesc.preferSoftwareAdapter = true;
        const core::result<std::unique_ptr<rhi::device>> probe = rhi::device::create(probeDesc);
        if (!probe.has_value()) {
            return probe.get_error();
        }
    }

    headless_engine_options fixtureOptions = {};
    fixtureOptions.softwareDevice = true;
    fixtureOptions.softwareBackend = backend;
    fixtureOptions.offscreenWidth = options.width;
    fixtureOptions.offscreenHeight = options.height;
    fixtureOptions.offscreenDebugView =
      options.aoDebugView ? engine::offscreen_debug_view::AMBIENT_OCCLUSION : engine::offscreen_debug_view::NONE;
    fixtureOptions.registerSystems = options.registerSystems;
    fixtureOptions.projectDirectory = options.projectDirectory.empty() ? nullptr : &options.projectDirectory;

    // Everything that outlives the fixture is allocated before it takes its memory baseline (render_with). The
    // generic form keeps '/' on every platform, so load_scene gets the same text for a project-relative path built
    // with operator/ on Windows as elsewhere; an absolute path stays absolute and a scheme path is unchanged.
    const std::string scenePathText = scenePath.generic_string();
    core::image picture(options.width, options.height);
    core::error failure(core::error_code::NONE, std::string(KEPT_MESSAGE_CAPACITY, ' '));
    bool rendered = false;
    bool rendererRunning = false;
    {
        headless_engine engine(fixtureOptions);
        rendererRunning = engine.renderer_enabled();
        if (rendererRunning) {
            rendered = render_with(engine, scenePathText, options.settleFrames, picture, failure);
        }
    }
    if (!rendererRunning) {
        return core::make_error(
          core::error_code::UNSUPPORTED,
          "golden_image::render_headless('{}'): the renderer did not start (this build has no shader index)",
          scenePath.generic_string()
        );
    }
    if (!rendered) {
        return failure;
    }
    return picture;
#else
    CONJURE_UNUSED(backend);
    return core::make_error(
      core::error_code::UNSUPPORTED,
      "golden_image::render_headless('{}'): this build has no renderer (CONJURE_WITH_RENDERER is off)",
      scenePath.generic_string()
    );
#endif
}

std::string_view golden_image::platform_backend_name() noexcept {
    if constexpr (CONJURE_PLATFORM_WINDOWS == 1) {
        return D3D12_BACKEND_NAME;
    } else {
        return VULKAN_BACKEND_NAME;
    }
}


/*===========================================================================*/
/*===========================================================================*/
// Comparison

golden_result golden_image::compare(
  std::string_view sceneName,
  const core::image &actual,
  const golden_options &options
) {
    golden_result verdict = {};
    verdict.referencePath = reference_path(sceneName, options);
    const std::filesystem::path outputDirectory = output_directory(sceneName, options);

    core::result<core::image> reference = load_reference(verdict.referencePath, options.referenceFormat);
    if (!reference.has_value()) {
        if (!reference.get_error().is(core::error_code::NOT_FOUND)) {
            if (environment().updateGoldens) {
                const std::string reason = std::format("was unreadable ({})", reference.get_error().to_string());
                rewrite_reference(verdict, sceneName, actual, options, reason);
                return verdict;
            }
            verdict.message = std::format(
              "golden '{}': reference {} is unreadable: {}",
              sceneName,
              verdict.referencePath.string(),
              reference.get_error().to_string()
            );
            verdict.actualPath = outputDirectory / "actual.png";
            save_image(actual, verdict.actualPath, verdict.message);
            return verdict;
        }

        verdict.referenceMissing = true;
        if (environment().updateGoldens) {
            rewrite_reference(verdict, sceneName, actual, options, "was missing");
            return verdict;
        }

        verdict.message = std::format(
          "golden '{}': reference {} is missing (run with --conjure-update-golden to create it)",
          sceneName,
          verdict.referencePath.string()
        );
        verdict.actualPath = outputDirectory / "actual.png";
        save_image(actual, verdict.actualPath, verdict.message);
        return verdict;
    }

    verdict = compare_images(reference.value(), actual, options);
    verdict.referencePath = reference_path(sceneName, options);
    if (!verdict.passed && environment().updateGoldens) {
        // A size mismatch included: the reference is regenerated, never resized (3.5).
        const std::string reason = std::format("was out of date ({})", verdict.message);
        rewrite_reference(verdict, sceneName, actual, options, reason);
        return verdict;
    }
    verdict.message = std::format("golden '{}': {}", sceneName, verdict.message);
    if (verdict.passed) {
        return verdict;
    }

    verdict.actualPath = outputDirectory / "actual.png";
    save_image(actual, verdict.actualPath, verdict.message);
    if (!verdict.dimensionMismatch) {
        verdict.diffPath = outputDirectory / "diff.png";
        save_image(make_diff(reference.value(), actual), verdict.diffPath, verdict.message);
    }
    return verdict;
}

golden_result golden_image::compare_images(
  const core::image &reference,
  const core::image &actual,
  const golden_options &options
) {
    golden_result verdict = {};
    if (reference.width() != actual.width() || reference.height() != actual.height()) {
        verdict.dimensionMismatch = true;
        verdict.message = std::format(
          "dimension mismatch: reference {}x{}, actual {}x{}",
          reference.width(),
          reference.height(),
          actual.width(),
          actual.height()
        );
        return verdict;
    }

    const std::span<const std::byte> expected = reference.pixels();
    const std::span<const std::byte> observed = actual.pixels();
    const usize pixelCount = expected.size() / core::image::BYTES_PER_PIXEL;
    u64 absoluteSum = 0;
    u32 mismatches = 0;
    for (usize pixel = 0; pixel < pixelCount; ++pixel) {
        const usize offset = pixel * core::image::BYTES_PER_PIXEL;
        u8 maxDelta = 0;
        for (usize channel = 0; channel < core::image::BYTES_PER_PIXEL; ++channel) {
            const u8 delta = channel_delta(expected[offset + channel], observed[offset + channel]);
            maxDelta = std::max(maxDelta, delta);
            absoluteSum += delta;
        }
        if (maxDelta > options.channelTolerance) {
            ++mismatches;
        }
    }

    verdict.mismatchPixelCount = mismatches;
    if (pixelCount > 0) {
        verdict.mismatchFraction = static_cast<f32>(mismatches) / static_cast<f32>(pixelCount);
        verdict.meanAbsoluteError =
          static_cast<f32>(absoluteSum) / static_cast<f32>(pixelCount * core::image::BYTES_PER_PIXEL);
    }
    verdict.passed = verdict.mismatchFraction <= options.maxMismatchFraction &&
      verdict.meanAbsoluteError <= options.maxMeanAbsoluteError;
    verdict.message = std::format(
      "{}: {} of {} pixels differ by more than {}/255 ({:.4f} %, limit {:.4f} %), "
      "mean absolute error {:.3f} (limit {:.3f})",
      verdict.passed ? "pass" : "fail",
      mismatches,
      pixelCount,
      options.channelTolerance,
      verdict.mismatchFraction * 100.0f,
      options.maxMismatchFraction * 100.0f,
      verdict.meanAbsoluteError,
      options.maxMeanAbsoluteError
    );
    return verdict;
}

core::image golden_image::make_diff(const core::image &reference, const core::image &actual) {
    if (reference.width() != actual.width() || reference.height() != actual.height()) {
        return core::image();
    }

    core::image diff(reference.width(), reference.height());
    const std::span<const std::byte> expected = reference.pixels();
    const std::span<const std::byte> observed = actual.pixels();
    const std::span<std::byte> output = diff.pixels();
    for (usize offset = 0; offset < output.size(); offset += core::image::BYTES_PER_PIXEL) {
        // compare_images counts alpha like any channel, so an alpha-only difference must show too: it is
        // folded into every colour channel (grey) while the diff itself stays opaque.
        const u8 alphaDelta = channel_delta(expected[offset + 3], observed[offset + 3]);
        for (usize channel = 0; channel < 3; ++channel) {
            const u8 colourDelta = channel_delta(expected[offset + channel], observed[offset + channel]);
            const u8 delta = std::max(colourDelta, alphaDelta);
            const u32 amplified = static_cast<u32>(delta) * DIFF_AMPLIFICATION;
            output[offset + channel] = static_cast<std::byte>(std::min<u32>(amplified, 255));
        }
        output[offset + 3] = static_cast<std::byte>(255);
    }
    return diff;
}


/*===========================================================================*/
/*===========================================================================*/
// Paths

std::filesystem::path golden_image::reference_path(std::string_view sceneName, const golden_options &options) {
    std::filesystem::path root = options.referenceRoot;
    if (root.empty()) {
        root = environment().repoAssetRoot.parent_path() / "golden" / "reference";
    }
    const std::string_view extension = options.referenceFormat == golden_reference_format::PNG ? ".png" : ".jxl";
    const std::string fileName = options.backendName + std::string(extension);
    return root / std::filesystem::path(sceneName) / std::filesystem::path(fileName);
}

std::filesystem::path golden_image::output_directory(std::string_view sceneName, const golden_options &options) {
    std::filesystem::path root = options.outputRoot;
    if (root.empty()) {
        root = environment().outputRoot / "golden";
    }
    return root / std::filesystem::path(sceneName) / std::filesystem::path(options.backendName);
}
