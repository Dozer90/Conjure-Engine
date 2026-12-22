#include "conjure/testing/doctest.h"

#include "conjure/testing/golden_image.h"
#include "conjure/testing/headless_engine.h"
#include "conjure/testing/log_capture.h"
#include "conjure/testing/temp_directory.h"
#include "conjure/testing/test_environment.h"
#include "support_engine_child_runner.h"

#include "conjure/core/error.h"
#include "conjure/core/image.h"
#include "conjure/core/platform_detect.h"
#include "conjure/core/process.h"
#include "conjure/core/result.h"
#include "conjure/engine/engine_config.h"
#include "conjure/engine/engine_error.h"
#include "conjure/rhi/backend.h"

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    #include "conjure/core/json/writer.h"
    #include "conjure/core/math.h"
    #include "conjure/core/string_id.h"
    #include "conjure/ecs/entity.h"
    #include "conjure/ecs/scheduler.h"
    #include "conjure/ecs/system.h"
    #include "conjure/ecs/system_phase.h"
    #include "conjure/engine/engine_context.h"
    #include "conjure/renderer/components.h"
    #include "conjure/scene/components.h"
    #include "conjure/scene/scene.h"
    #include "conjure/scene/scene_serializer.h"
    #include "engine/subsystems/renderer_components.h"
#endif

#include <array>
#include <cstdlib>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

// golden_image.h: the pure comparison, the references on disk in both formats (the file-mechanics cases name PNG
// explicitly; JPEG XL is the default, W5-GOLDEN-NIGHTLY-C), update mode through a second process, and
// render_headless: its refusals everywhere and, on D3D12's software adapter (WARP), a one-quad scene. The [gpu]
// cases name "d3d12" explicitly, never platform_backend_name(), and need the D3D12-only probe that
// test_headless_engine.cpp installs: where D3D12 is not compiled they report 77.

using namespace conjure;
using namespace conjure::core;
using namespace conjure::testing;

namespace {
    constexpr u32 WIDTH = 64;
    constexpr u32 HEIGHT = 32;

    [[nodiscard]] image solid(u32 width, u32 height, rgba8 colour) {
        image result(width, height);
        result.fill(colour);
        return result;
    }

    /// <summary>
    /// A copy of 'base' with a side x side square of 'colour' in its top-left corner.
    /// </summary>
    [[nodiscard]] image with_block(const image &base, u32 side, rgba8 colour) {
        image result = base;
        for (u32 y = 0; y < side; ++y) {
            for (u32 x = 0; x < side; ++x) {
                result.set_pixel(x, y, colour);
            }
        }
        return result;
    }

    [[nodiscard]] bool file_exists(const std::filesystem::path &path) {
        std::error_code ignored = {};
        return std::filesystem::is_regular_file(path, ignored);
    }

    /// <summary>
    /// Options pointing both roots into a scratch directory so nothing touches the repository, with the reference
    /// format each case names explicitly.
    /// </summary>
    [[nodiscard]] golden_options scratch_options(const temp_directory &scratch, golden_reference_format format) {
        golden_options options = {};
        options.referenceRoot = scratch.file("reference");
        options.outputRoot = scratch.file("output");
        options.referenceFormat = format;
        return options;
    }

    /// <summary>
    /// An image whose every pixel differs from its neighbours in colour and alpha, so a lossy or channel-swapping
    /// round trip shows.
    /// </summary>
    [[nodiscard]] image gradient(u32 width, u32 height) {
        image result(width, height);
        for (u32 y = 0; y < height; ++y) {
            for (u32 x = 0; x < width; ++x) {
                const u8 red = static_cast<u8>((x * 37u + y * 11u) & 0xFFu);
                const u8 green = static_cast<u8>((x * 5u + y * 53u) & 0xFFu);
                const u8 blue = static_cast<u8>((x * y + 7u) & 0xFFu);
                const u8 alpha = static_cast<u8>(255u - ((x + y) & 0x3Fu));
                result.set_pixel(x, y, rgba8{red, green, blue, alpha});
            }
        }
        return result;
    }

    /// <summary>
    /// Writes the PNG of 'source' to 'path' (creating the folder), whatever extension the path carries.
    /// </summary>
    void write_png_bytes(const image &source, const std::filesystem::path &path) {
        std::error_code failure = {};
        std::filesystem::create_directories(path.parent_path(), failure);
        REQUIRE_FALSE(failure);
        CONJURE_REQUIRE_OK(source.save_png(path));
    }

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    // The quad of the one-quad scene is a 1 m sprite without a texture, so the renderer draws its white fallback
    // tinted by the sprite's linear colour (1, 0.5, 0) and the scene needs no asset at all. Without
    // post-processing the colour encodes to sRGB (255, 188, 0); the view's background is opaque black.
    const math::vec4 QUAD_LINEAR_COLOUR = math::vec4(1.0f, 0.5f, 0.0f, 1.0f);
    constexpr rgba8 QUAD_COLOUR{255, 188, 0, 255};
    constexpr rgba8 BACKGROUND_COLOUR{0, 0, 0, 255};

    // How often the system the one-quad render's registerSystems hook adds ran in this process. The fixture's
    // warm-up application registers it too but never steps a frame, so only the rendering fixture's frames
    // count: one run per frame (UPDATE phase).
    u32 sQuadSystemRuns = 0;
    bool sQuadRegistrationFailed = false;

    constexpr string_id QUAD_PROBE_SYSTEM("testing.golden_image.quad_probe");

    /// <summary>
    /// The registerSystems hook of the one-quad render: adds a MAIN_THREAD system that counts its runs, to show
    /// render_headless installs the hook in the application it steps.
    /// </summary>
    void register_quad_probe(ecs::scheduler &scheduler, engine::engine_context &) {
        // Built by hand: the system touches no component, so it declares no access.
        ecs::system_desc probe = {};
        probe.name = QUAD_PROBE_SYSTEM;
        probe.phase = ecs::system_phase::UPDATE;
        probe.flags = ecs::system_flags::MAIN_THREAD;
        probe.run = [](ecs::system_context &) {
            ++sQuadSystemRuns;
        };
        if (!scheduler.add_system(std::move(probe)).has_value()) {
            sQuadRegistrationFailed = true;
        }
    }

    /// <summary>
    /// The JSON of a scene saved by the engine: empty, or a 1 m quad (a sprite) at the origin and a camera 3 m in
    /// front of it, which covers the middle 29 % of the picture under the default 60 degree field of view.
    /// </summary>
    [[nodiscard]] std::string authored_scene_json(bool withQuadAndCamera) {
        headless_engine_options authoring = {};
        authoring.enablePhysics = false;
        authoring.enableAudio = false;
        authoring.checkMemory = false;   // the returned text outlives this authoring fixture
        headless_engine engine(authoring);
        REQUIRE(engine.renderer_enabled());   // the renderer subsystem registers the renderer components
        scene::scene &draft = engine.active_scene();
        draft.set_name(withQuadAndCamera ? "one_quad" : "empty");
        if (withQuadAndCamera) {
            const core::result<ecs::entity> quad = draft.create_entity(core::string_id("quad"));
            CONJURE_REQUIRE_OK(quad);
            renderer::sprite_component sprite = {};
            sprite.colour = QUAD_LINEAR_COLOUR;
            CONJURE_REQUIRE_OK(engine.world().add<renderer::sprite_component>(quad.value(), sprite));

            const core::result<ecs::entity> camera = draft.create_entity(core::string_id("camera"));
            CONJURE_REQUIRE_OK(camera);
            scene::local_transform place = {};
            place.position = math::vec3(0.0f, 0.0f, 3.0f);
            CONJURE_REQUIRE_OK(draft.set_local_transform(camera.value(), place));
            renderer::camera_component lens = {};
            lens.postProcess = false;
            CONJURE_REQUIRE_OK(engine.world().add<renderer::camera_component>(camera.value(), lens));
        }
        core::json::writer out = {};
        CONJURE_REQUIRE_OK(scene::scene_serializer::save_scene(draft, out));
        return out.finish();
    }

    /// <summary>
    /// The options of a one-quad render on D3D12's software adapter.
    /// </summary>
    [[nodiscard]] golden_options quad_render_options(u32 width, u32 height) {
        golden_options options = {};
        options.backendName = "d3d12";
        options.width = width;
        options.height = height;
        options.registerSystems = &register_quad_probe;
        return options;
    }

    // Check the warm-up and the render together, once the engine has returned from both registration hooks.
    [[nodiscard]] result<image> render_quad(const std::filesystem::path &scenePath, const golden_options &options) {
        sQuadRegistrationFailed = false;
        result<image> rendered = golden_image::render_headless(scenePath, options);
        REQUIRE_FALSE(sQuadRegistrationFailed);
        return rendered;
    }

#endif

    /// <summary>
    /// Runs this executable again with --conjure-update-golden and a -tc filter (a comma-separated list of
    /// case names): updateGoldens is a start-up setting, so update mode is only observable from a second
    /// process (support_engine_child_runner.h clears the CONJURE_TEST_* variables of the shell).
    /// </summary>
    [[nodiscard]] process_result run_in_update_mode(std::string_view caseFilter) {
        return run_support_engine_program(
          CONJURE_SUPPORT_ENGINE_TESTS_PATH,
          {std::string("-tc=") + std::string(caseFilter), "--conjure-isolated", "--conjure-update-golden"}
        );
    }
}

TEST_SUITE("testing/golden_image") {

    /*-----------------------------------------------------------------------*/
    // Pure comparison

    TEST_CASE("golden_image - identical images pass") {
        const image reference = solid(WIDTH, HEIGHT, rgba8{10, 20, 30, 255});
        const golden_result verdict = golden_image::compare_images(reference, reference, golden_options{});

        CHECK(verdict.passed);
        CHECK_FALSE(verdict.dimensionMismatch);
        CHECK(verdict.mismatchPixelCount == 0);
        CHECK(verdict.mismatchFraction == doctest::Approx(0.0f));
        CHECK(verdict.meanAbsoluteError == doctest::Approx(0.0f));
        CHECK(verdict.message.starts_with("pass"));
    }

    TEST_CASE("golden_image - one pixel off by five passes") {
        const image reference = solid(WIDTH, HEIGHT, rgba8{100, 100, 100, 255});
        image actual = reference;
        actual.set_pixel(3, 4, rgba8{105, 100, 100, 255});

        const golden_result verdict = golden_image::compare_images(reference, actual, golden_options{});

        CHECK(verdict.passed);
        CHECK(verdict.mismatchPixelCount == 1);
        CHECK(verdict.mismatchFraction == doctest::Approx(1.0f / static_cast<f32>(WIDTH * HEIGHT)));
        CHECK(verdict.meanAbsoluteError == doctest::Approx(5.0f / static_cast<f32>(WIDTH * HEIGHT * 4)));
    }

    TEST_CASE("golden_image - a delta within the channel tolerance is not a mismatch") {
        const image reference = solid(WIDTH, HEIGHT, rgba8{100, 100, 100, 255});
        image actual = reference;
        actual.set_pixel(0, 0, rgba8{103, 97, 100, 255});

        const golden_result verdict = golden_image::compare_images(reference, actual, golden_options{});

        CHECK(verdict.passed);
        CHECK(verdict.mismatchPixelCount == 0);
        CHECK(verdict.meanAbsoluteError > 0.0f);
    }

    TEST_CASE("golden_image - one percent of pixels off fails") {
        const image reference = solid(WIDTH, HEIGHT, rgba8{0, 0, 0, 255});
        image actual = reference;
        const u32 offPixels = WIDTH * HEIGHT / 100;   // 1 % of 2048 pixels
        for (u32 index = 0; index < offPixels; ++index) {
            actual.set_pixel(index % WIDTH, index / WIDTH, rgba8{50, 0, 0, 255});
        }

        const golden_result verdict = golden_image::compare_images(reference, actual, golden_options{});

        CHECK_FALSE(verdict.passed);
        CHECK(verdict.mismatchPixelCount == offPixels);
        CHECK(verdict.mismatchFraction > golden_options{}.maxMismatchFraction);
        CHECK(verdict.meanAbsoluteError <= golden_options{}.maxMeanAbsoluteError);
        CHECK(verdict.message.starts_with("fail"));
    }

    TEST_CASE("golden_image - a wholly wrong 33x33 block passes the default limits") {
        // The blind spot D11 documents: at 640x360 up to 0.5 % of the pixels (1,152) may be wholly wrong while the
        // mean absolute error stays under 1.0, so a small missing object passes and the reference review of 6.2 is
        // the guard. Limits tight enough to reject this block (a mean absolute error limit below 0.904 or a mismatch
        // fraction below 0.47 %) flip the first verdict.
        const golden_options defaults = {};
        const rgba8 white = rgba8{255, 255, 255, 255};
        const u32 blockSide = 33;
        const u32 blockPixels = blockSide * blockSide;
        const f32 pixelCount = static_cast<f32>(defaults.width * defaults.height);
        const image reference = solid(defaults.width, defaults.height, rgba8{0, 0, 0, 255});
        const image block = with_block(reference, blockSide, white);
        const image largerBlock = with_block(reference, blockSide + 1, white);
        const f32 expectedError = static_cast<f32>(blockPixels) * 3.0f * 255.0f / (pixelCount * 4.0f);   // 0.904

        const golden_result verdict = golden_image::compare_images(reference, block, defaults);

        CHECK(verdict.passed);
        CHECK(verdict.mismatchPixelCount == blockPixels);
        CHECK(verdict.mismatchFraction == doctest::Approx(static_cast<f32>(blockPixels) / pixelCount));
        CHECK(verdict.meanAbsoluteError == doctest::Approx(expectedError));
        CHECK(verdict.meanAbsoluteError < defaults.maxMeanAbsoluteError);
        CHECK(verdict.message.starts_with("pass"));

        // One row and one column more cross the 0.5 % line; the mismatch fraction fails it, not the mean error.
        const golden_result larger = golden_image::compare_images(reference, largerBlock, defaults);

        CHECK_FALSE(larger.passed);
        CHECK(larger.mismatchPixelCount == (blockSide + 1) * (blockSide + 1));
        CHECK(larger.mismatchFraction > defaults.maxMismatchFraction);
        CHECK(larger.meanAbsoluteError <= defaults.maxMeanAbsoluteError);
    }

    TEST_CASE("golden_image - a mean absolute error above the limit fails without any pixel mismatch") {
        const image reference = solid(WIDTH, HEIGHT, rgba8{100, 100, 100, 255});
        const image actual = solid(WIDTH, HEIGHT, rgba8{102, 102, 102, 255});

        const golden_result verdict = golden_image::compare_images(reference, actual, golden_options{});

        CHECK_FALSE(verdict.passed);
        CHECK(verdict.mismatchPixelCount == 0);
        CHECK(verdict.meanAbsoluteError == doctest::Approx(1.5f));   // three of four channels off by two
    }

    TEST_CASE("golden_image - looser options accept what the defaults reject") {
        const image reference = solid(WIDTH, HEIGHT, rgba8{0, 0, 0, 255});
        const image actual = solid(WIDTH, HEIGHT, rgba8{6, 0, 0, 255});
        golden_options loose = {};
        loose.channelTolerance = 8;
        loose.maxMeanAbsoluteError = 2.0f;

        CHECK_FALSE(golden_image::compare_images(reference, actual, golden_options{}).passed);
        CHECK(golden_image::compare_images(reference, actual, loose).passed);
    }

    TEST_CASE("golden_image - a size mismatch fails immediately") {
        const image reference = solid(WIDTH, HEIGHT, rgba8{});
        const image actual = solid(WIDTH, HEIGHT + 1, rgba8{});

        const golden_result verdict = golden_image::compare_images(reference, actual, golden_options{});

        CHECK_FALSE(verdict.passed);
        CHECK(verdict.dimensionMismatch);
        CHECK(verdict.mismatchPixelCount == 0);
        CHECK(verdict.message.find("dimension mismatch") != std::string::npos);
        CHECK(golden_image::make_diff(reference, actual).is_empty());
    }

    TEST_CASE("golden_image - two empty images compare as a pass") {
        const golden_result verdict = golden_image::compare_images(image(), image(), golden_options{});

        CHECK(verdict.passed);
        CHECK(verdict.mismatchPixelCount == 0);
    }

    TEST_CASE("golden_image - make_diff amplifies the channel delta eight times and clamps") {
        const image reference = solid(4, 2, rgba8{100, 100, 100, 255});
        image actual = reference;
        actual.set_pixel(1, 1, rgba8{101, 90, 160, 255});

        const image diff = golden_image::make_diff(reference, actual);

        REQUIRE(diff.width() == 4);
        REQUIRE(diff.height() == 2);
        CHECK(diff.pixel(0, 0) == rgba8{0, 0, 0, 255});
        CHECK(diff.pixel(1, 1) == rgba8{8, 80, 255, 255});
    }

    TEST_CASE("golden_image - make_diff draws an alpha-only difference as grey") {
        const image reference = solid(4, 2, rgba8{100, 100, 100, 255});
        image actual = reference;
        actual.set_pixel(1, 1, rgba8{100, 100, 100, 250});

        const image diff = golden_image::make_diff(reference, actual);

        REQUIRE(diff.width() == 4);
        REQUIRE(diff.height() == 2);
        CHECK(diff.pixel(0, 0) == rgba8{0, 0, 0, 255});
        CHECK(diff.pixel(1, 1) == rgba8{40, 40, 40, 255});

        // A fully transparent copy fails the comparison on alpha alone, and the diff shows every pixel of it.
        const image transparent = solid(4, 2, rgba8{100, 100, 100, 0});
        CHECK_FALSE(golden_image::compare_images(reference, transparent, golden_options{}).passed);
        const image transparentDiff = golden_image::make_diff(reference, transparent);
        for (u32 y = 0; y < transparentDiff.height(); ++y) {
            for (u32 x = 0; x < transparentDiff.width(); ++x) {
                CAPTURE(x);
                CAPTURE(y);
                CHECK(transparentDiff.pixel(x, y) == rgba8{255, 255, 255, 255});
            }
        }
    }

    /*-----------------------------------------------------------------------*/
    // References on disk

    TEST_CASE("golden_image - a missing reference is reported and the actual image is written") {
        temp_directory scratch("golden_missing");
        const golden_options options = scratch_options(scratch, golden_reference_format::PNG);
        const image actual = solid(WIDTH, HEIGHT, rgba8{1, 2, 3, 255});

        if (environment().updateGoldens) {
            // The update-mode half of this case runs in the child process spawned below.
            const golden_result verdict = golden_image::compare("missing_scene", actual, options);
            CHECK(verdict.passed);
            CHECK(verdict.referenceMissing);
            CHECK(verdict.referenceWritten);
            CHECK(file_exists(verdict.referencePath));
            const result<image> written = image::load_file(verdict.referencePath);
            CONJURE_REQUIRE_OK(written);
            CHECK(written.value() == actual);
            return;
        }

        const golden_result verdict = golden_image::compare("missing_scene", actual, options);

        CHECK_FALSE(verdict.passed);
        CHECK(verdict.referenceMissing);
        CHECK_FALSE(verdict.referenceWritten);
        CHECK(verdict.referencePath == scratch.file("reference") / "missing_scene" / "null.png");
        CHECK_FALSE(file_exists(verdict.referencePath));
        CHECK(verdict.actualPath == scratch.file("output") / "missing_scene" / "null" / "actual.png");
        CHECK(file_exists(verdict.actualPath));
        CHECK(verdict.diffPath.empty());
        CHECK(verdict.message.find("--conjure-update-golden") != std::string::npos);
    }

    TEST_CASE("golden_image - update mode writes the missing reference and passes") {
        log_capture logs = {};

        const process_result run = run_in_update_mode(
          "golden_image - a missing reference is reported and the actual image is written,"
          "golden_image - a JPEG XL reference written in update mode reads back the same pixels"
        );

        CHECK_MESSAGE(run.exitCode == 0, run.standardOutput);
        CHECK(selected_case_count(run.standardOutput) == std::optional<u32>(2));
    }

    TEST_CASE("golden_image - update mode rewrites an out-of-date, resized or unreadable reference and passes") {
        // The update-mode halves of the four failing cases below; the passing comparison rides along to show
        // that update mode never rewrites a reference that passes. No case name holds a comma (-tc splits on it).
        log_capture logs = {};

        const process_result run = run_in_update_mode(
          "golden_image - an existing reference is compared and a failure writes actual and diff,"
          "golden_image - a reference of another size fails without a diff image,"
          "golden_image - an unreadable reference is reported as a failure,"
          "golden_image - a .jxl reference holding PNG bytes is unreadable,"
          "golden_image - a passing comparison writes nothing"
        );

        CHECK_MESSAGE(run.exitCode == 0, run.standardOutput);
        CHECK(selected_case_count(run.standardOutput) == std::optional<u32>(5));
    }

    TEST_CASE("golden_image - an existing reference is compared and a failure writes actual and diff") {
        temp_directory scratch("golden_failure");
        const golden_options options = scratch_options(scratch, golden_reference_format::PNG);
        const image reference = solid(WIDTH, HEIGHT, rgba8{40, 40, 40, 255});
        const std::filesystem::path referencePath = golden_image::reference_path("shadows", options);
        std::error_code failure = {};
        std::filesystem::create_directories(referencePath.parent_path(), failure);
        REQUIRE_FALSE(failure);
        CONJURE_REQUIRE_OK(reference.save_png(referencePath));

        const image actual = solid(WIDTH, HEIGHT, rgba8{90, 40, 40, 255});
        const golden_result verdict = golden_image::compare("shadows", actual, options);
        const result<image> stored = image::load_file(referencePath);
        CONJURE_REQUIRE_OK(stored);

        CHECK_FALSE(verdict.referenceMissing);
        CHECK(verdict.mismatchPixelCount == WIDTH * HEIGHT);
        if (environment().updateGoldens) {
            // The update-mode half of this case runs in the child process of the update-mode case above.
            CHECK(verdict.passed);
            CHECK(verdict.referenceWritten);
            CHECK(verdict.actualPath.empty());
            CHECK(verdict.diffPath.empty());
            CHECK(verdict.message.find("was out of date") != std::string::npos);
            CHECK(stored.value() == actual);
            CHECK_FALSE(std::filesystem::exists(scratch.file("output"), failure));
            return;
        }

        CHECK_FALSE(verdict.passed);
        CHECK_FALSE(verdict.referenceWritten);
        CHECK(stored.value() == reference);
        CHECK(verdict.actualPath == golden_image::output_directory("shadows", options) / "actual.png");
        CHECK(verdict.diffPath == golden_image::output_directory("shadows", options) / "diff.png");
        CHECK(file_exists(verdict.actualPath));
        CHECK(file_exists(verdict.diffPath));
        CHECK(verdict.message.starts_with("golden 'shadows': fail"));

        const result<image> diff = image::load_file(verdict.diffPath);
        CONJURE_REQUIRE_OK(diff);
        CHECK(diff->pixel(0, 0) == rgba8{255, 0, 0, 255});
    }

    TEST_CASE("golden_image - a passing comparison writes nothing") {
        temp_directory scratch("golden_pass");
        const golden_options options = scratch_options(scratch, golden_reference_format::PNG);
        const image reference = solid(WIDTH, HEIGHT, rgba8{40, 40, 40, 255});
        const std::filesystem::path referencePath = golden_image::reference_path("ibl_only", options);
        std::error_code failure = {};
        std::filesystem::create_directories(referencePath.parent_path(), failure);
        REQUIRE_FALSE(failure);
        CONJURE_REQUIRE_OK(reference.save_png(referencePath));

        const golden_result verdict = golden_image::compare("ibl_only", reference, options);

        CHECK(verdict.passed);
        CHECK_FALSE(verdict.referenceWritten);   // in update mode too: a pass is never rewritten
        CHECK(verdict.actualPath.empty());
        CHECK(verdict.diffPath.empty());
        CHECK_FALSE(std::filesystem::exists(scratch.file("output"), failure));
    }

    TEST_CASE("golden_image - a reference of another size fails without a diff image") {
        temp_directory scratch("golden_size");
        const golden_options options = scratch_options(scratch, golden_reference_format::PNG);
        const std::filesystem::path referencePath = golden_image::reference_path("sprites", options);
        std::error_code failure = {};
        std::filesystem::create_directories(referencePath.parent_path(), failure);
        REQUIRE_FALSE(failure);
        CONJURE_REQUIRE_OK(solid(8, 8, rgba8{}).save_png(referencePath));

        const golden_result verdict = golden_image::compare("sprites", solid(WIDTH, HEIGHT, rgba8{}), options);
        const result<image> stored = image::load_file(referencePath);
        CONJURE_REQUIRE_OK(stored);

        CHECK(verdict.dimensionMismatch);
        CHECK(verdict.diffPath.empty());
        if (environment().updateGoldens) {
            // Regenerated, never resized (3.5): the new reference has the actual image's size.
            CHECK(verdict.passed);
            CHECK(verdict.referenceWritten);
            CHECK(verdict.actualPath.empty());
            CHECK(stored->width() == WIDTH);
            CHECK(stored->height() == HEIGHT);
            return;
        }

        CHECK_FALSE(verdict.passed);
        CHECK_FALSE(verdict.referenceWritten);
        CHECK(stored->width() == 8);
        CHECK(file_exists(verdict.actualPath));
    }

    TEST_CASE("golden_image - an unreadable reference is reported as a failure") {
        temp_directory scratch("golden_unreadable");
        const golden_options options = scratch_options(scratch, golden_reference_format::PNG);
        const std::filesystem::path referencePath = golden_image::reference_path("corrupt", options);
        std::error_code failure = {};
        std::filesystem::create_directories(referencePath.parent_path(), failure);
        REQUIRE_FALSE(failure);
        CONJURE_REQUIRE_OK(scratch.write_text("reference/corrupt/null.png", "this is not a png"));

        const image actual = solid(WIDTH, HEIGHT, rgba8{});
        const golden_result verdict = golden_image::compare("corrupt", actual, options);

        CHECK_FALSE(verdict.referenceMissing);
        CHECK(verdict.message.find("unreadable") != std::string::npos);
        if (environment().updateGoldens) {
            CHECK(verdict.passed);
            CHECK(verdict.referenceWritten);
            CHECK(verdict.message.find("was unreadable") != std::string::npos);
            CHECK(verdict.actualPath.empty());
            const result<image> rewritten = image::load_file(referencePath);
            CONJURE_REQUIRE_OK(rewritten);
            CHECK(rewritten.value() == actual);
            return;
        }

        CHECK_FALSE(verdict.passed);
        CHECK_FALSE(verdict.referenceWritten);
        CHECK(file_exists(verdict.actualPath));
    }

    TEST_CASE("golden_image - a JPEG XL reference written in update mode reads back the same pixels") {
        temp_directory scratch("golden_jxl");
        const golden_options options = scratch_options(scratch, golden_reference_format::JPEG_XL);
        const image actual = gradient(WIDTH, HEIGHT);
        const std::filesystem::path referencePath = scratch.file("reference") / "jxl_scene" / "null.jxl";
        CHECK(golden_image::reference_path("jxl_scene", options) == referencePath);

        const golden_result verdict = golden_image::compare("jxl_scene", actual, options);
        CHECK(verdict.referenceMissing);
        CHECK(verdict.referencePath == referencePath);
        if (!environment().updateGoldens) {
            // The update-mode half runs in the child process of the first update-mode case above.
            CHECK_FALSE(verdict.passed);
            CHECK_FALSE(verdict.referenceWritten);
            CHECK_FALSE(file_exists(referencePath));
            CHECK(verdict.actualPath == scratch.file("output") / "jxl_scene" / "null" / "actual.png");
            CHECK(file_exists(verdict.actualPath));
            return;
        }
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        CHECK(verdict.passed);
        CHECK(verdict.referenceWritten);
        CHECK(verdict.actualPath.empty());
        REQUIRE(file_exists(referencePath));
        // A PNG of the same picture is not what was written: the file is JPEG XL, and it is lossless.
        const result<image> asPng = image::load_file(referencePath);
        CHECK_FALSE(asPng.has_value());
        golden_options exact = options;
        exact.channelTolerance = 0;
        exact.maxMismatchFraction = 0.0f;
        exact.maxMeanAbsoluteError = 0.0f;
        const golden_result reread = golden_image::compare("jxl_scene", actual, exact);
        CHECK(reread.passed);
        CHECK_FALSE(reread.referenceWritten);   // a pass is never rewritten
        CHECK(reread.mismatchPixelCount == 0);
        CHECK(reread.meanAbsoluteError == doctest::Approx(0.0f));
        std::error_code failure = {};
        CHECK_FALSE(std::filesystem::exists(scratch.file("output"), failure));
#else
        // JPEG XL is written by the renderer module: without it the reference cannot be stored and the case fails.
        CHECK_FALSE(verdict.passed);
        CHECK_FALSE(verdict.referenceWritten);
        CHECK(verdict.message.find("leaves out") != std::string::npos);
        CHECK_FALSE(file_exists(referencePath));
#endif
    }

    TEST_CASE("golden_image - a .jxl reference holding PNG bytes is unreadable") {
        temp_directory scratch("golden_jxl_png");
        const golden_options options = scratch_options(scratch, golden_reference_format::JPEG_XL);
        const std::filesystem::path referencePath = golden_image::reference_path("renamed", options);
        const image stored = solid(WIDTH, HEIGHT, rgba8{9, 8, 7, 255});
        write_png_bytes(stored, referencePath);

        // The very picture the PNG holds: a reader that took any image format would pass this comparison.
        const golden_result verdict = golden_image::compare("renamed", stored, options);

        CHECK_FALSE(verdict.referenceMissing);
        CHECK(verdict.message.find("unreadable") != std::string::npos);
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        CHECK(verdict.message.find("is not a JPEG XL file") != std::string::npos);
#else
        CHECK(verdict.message.find("leaves out") != std::string::npos);
#endif
        if (environment().updateGoldens) {
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
            // Rewritten in the format the options name: the file is JPEG XL now and reads back as the picture.
            CHECK(verdict.passed);
            CHECK(verdict.referenceWritten);
            CHECK(verdict.message.find("was unreadable") != std::string::npos);
            CHECK_FALSE(image::load_file(referencePath).has_value());
            CHECK(golden_image::compare("renamed", stored, options).passed);
#else
            CHECK_FALSE(verdict.passed);
            CHECK_FALSE(verdict.referenceWritten);
#endif
            return;
        }

        CHECK_FALSE(verdict.passed);
        CHECK_FALSE(verdict.referenceWritten);
        CHECK(file_exists(verdict.actualPath));
        const result<image> untouched = image::load_file(referencePath);
        CONJURE_REQUIRE_OK(untouched);
        CHECK(untouched.value() == stored);
    }

    TEST_CASE("golden_image - default paths point at the repository references and the test output root") {
        golden_options options = {};
        options.backendName = "d3d12";
        CHECK(options.referenceFormat == golden_reference_format::JPEG_XL);

        const std::filesystem::path reference = golden_image::reference_path("pbr_spheres", options);
        const std::filesystem::path output = golden_image::output_directory("pbr_spheres", options);

        // References are lossless JPEG XL by default (W5-GOLDEN-NIGHTLY-C); PNG only when a case names it.
        const std::filesystem::path repositoryGolden = environment().repoAssetRoot.parent_path() / "golden";
        CHECK(reference == repositoryGolden / "reference" / "pbr_spheres" / "d3d12.jxl");
        CHECK(output == environment().outputRoot / "golden" / "pbr_spheres" / "d3d12");
        options.referenceFormat = golden_reference_format::PNG;
        CHECK(golden_image::reference_path("pbr_spheres", options).filename() == "d3d12.png");
        CHECK(golden_image::output_directory("pbr_spheres", options) == output);
    }

    /*-----------------------------------------------------------------------*/
    // Rendering

    TEST_CASE("golden_image - platform_backend_name is d3d12 on Windows and vulkan elsewhere") {
        if constexpr (CONJURE_PLATFORM_WINDOWS == 1) {
            CHECK(golden_image::platform_backend_name() == "d3d12");
        } else {
            CHECK(golden_image::platform_backend_name() == "vulkan");
        }
        // The name and headless_engine's default software backend agree.
        const bool d3d12 = golden_image::platform_backend_name() == "d3d12";
        CHECK(d3d12 == (platform_software_backend() == software_device_backend::D3D12));
    }

    TEST_CASE("golden_image - render_offscreen is refused while golden images are disabled") {
        if (environment().goldenEnabled) {
            MESSAGE("golden images are enabled in this build; the gate cannot be observed here");
            return;
        }
        golden_options options = {};
        options.backendName = "d3d12";
        const result<image> rendered = golden_image::render_offscreen("never_read.scene.json", options);

        CONJURE_CHECK_ERROR(rendered, error_code::UNSUPPORTED);
        CHECK(rendered.get_error().message().find("CONJURE_TEST_GOLDEN_IMAGES") != std::string_view::npos);
    }

    TEST_CASE("golden_image - render_headless rejects a zero size") {
        golden_options options = {};
        options.backendName = "d3d12";
        SUBCASE("zero width") {
            options.width = 0;
        }
        SUBCASE("zero height") {
            options.height = 0;
        }
        CONJURE_CHECK_ERROR(golden_image::render_headless("unused.scene.json", options), error_code::INVALID_ARGUMENT);
    }

    TEST_CASE("golden_image - render_headless rejects what it cannot render before building a fixture") {
        temp_directory scratch("golden_reject");
        const std::filesystem::path absoluteScene = scratch.file("never_read.scene.json");
        golden_options options = {};
        options.backendName = "d3d12";
        std::filesystem::path scenePath = absoluteScene;
        std::string_view expected = "";
        SUBCASE("a width above the largest off-screen target") {
            options.width = engine::MAX_OFFSCREEN_EXTENT + 1;
            expected = "exceeds";
        }
        SUBCASE("a height above the largest off-screen target") {
            options.height = engine::MAX_OFFSCREEN_EXTENT + 1;
            expected = "exceeds";
        }
        SUBCASE("a relative scene path without a project") {
            scenePath = "scenes/never_read.scene.json";
            expected = "must be absolute";
        }
        SUBCASE("a scheme-qualified scene path without a project") {
            scenePath = "assets://scenes/never_read.scene.json";
            expected = "must be absolute";
        }
        CAPTURE(scenePath.generic_string());

        const result<image> rendered = golden_image::render_headless(scenePath, options);

        CONJURE_CHECK_ERROR(rendered, error_code::INVALID_ARGUMENT);
        REQUIRE_FALSE(rendered.has_value());
        CHECK(rendered.get_error().message().find(expected) != std::string_view::npos);
        CHECK_FALSE(file_exists(absoluteScene));
    }

    TEST_CASE("golden_image - render_headless returns the error of a project that does not load") {
        // Checked before any fixture is built, so the caller gets engine::project::load's error back instead of the
        // fixture failing the case; the order holds on every platform and without the renderer.
        temp_directory scratch("golden_project");
        golden_options options = {};
        options.backendName = "d3d12";
        engine::engine_error expected = engine::engine_error::PROJECT_NOT_FOUND;
        SUBCASE("a project directory that does not exist") {
            options.projectDirectory = scratch.file("missing_project");
        }
        SUBCASE("a project.json that is not JSON") {
            CONJURE_REQUIRE_OK(scratch.write_text("broken_project/project.json", "{this is not json"));
            options.projectDirectory = scratch.file("broken_project");
            expected = engine::engine_error::PROJECT_PARSE_FAILED;
        }
        CAPTURE(options.projectDirectory.generic_string());

        const result<image> rendered = golden_image::render_headless("scenes/never_read.scene.json", options);

        CONJURE_CHECK_ERROR(rendered, expected);
        CHECK_FALSE(rendered.has_value());
    }

    TEST_CASE("golden_image - render_headless names only d3d12 and vulkan as backends") {
        temp_directory scratch("golden_backend_names");
        constexpr std::array<std::string_view, 6> NAMES = {"null", "", "D3D12", "Vulkan", "metal", "d3d12 "};
        for (const std::string_view name : NAMES) {
            CAPTURE(name);
            golden_options options = {};
            options.backendName = std::string(name);

            const result<image> rendered = golden_image::render_headless(scratch.file("unused.scene.json"), options);

            CONJURE_CHECK_ERROR(rendered, error_code::INVALID_ARGUMENT);
            REQUIRE_FALSE(rendered.has_value());
            CHECK(rendered.get_error().message().find("cannot render") != std::string_view::npos);
        }
    }

    TEST_CASE("golden_image - render_headless is UNSUPPORTED for a backend this build cannot render on") {
        // D3D12 is compiled on Windows only and Vulkan where CONJURE_RHI_VULKAN is on, so which names reach this
        // refusal depends on the platform and the configuration; without the renderer both do.
        temp_directory scratch("golden_backend_missing");
        constexpr std::array<std::string_view, 2> NAMES = {"d3d12", "vulkan"};
        u32 refused = 0;
        for (const std::string_view name : NAMES) {
            CAPTURE(name);
            const rhi::graphics_backend backend =
              name == "d3d12" ? rhi::graphics_backend::D3D12 : rhi::graphics_backend::VULKAN;
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
            if (rhi::is_backend_compiled(backend)) {
                continue;
            }
#else
            CONJURE_UNUSED(backend);
#endif
            golden_options options = {};
            options.backendName = std::string(name);

            const result<image> rendered = golden_image::render_headless(scratch.file("unused.scene.json"), options);

            CONJURE_CHECK_ERROR(rendered, error_code::UNSUPPORTED);
            REQUIRE_FALSE(rendered.has_value());
            const std::string_view message = rendered.get_error().message();
            CAPTURE(message);
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
            // The refusal names the rhi backend the name maps to, which pins that mapping wherever it is missing.
            const std::string needs = std::string("needs the ") + std::string(rhi::to_string(backend)) + " rhi backend";
            CHECK(message.find(needs) != std::string_view::npos);
            CHECK(message.find("is not compiled into this build") != std::string_view::npos);
            CHECK(message.find(name) != std::string_view::npos);
#else
            CHECK(message.find("CONJURE_WITH_RENDERER") != std::string_view::npos);
#endif
            ++refused;
        }
        if (refused == 0) {
            MESSAGE("both D3D12 and Vulkan are compiled into this build; the refusal cannot be observed here");
        }
    }

    TEST_CASE("regression - render_headless refuses instead of returning an image nothing rendered into") {
        // Before W5-GOLDEN-NIGHTLY-C render_headless refused every scene with UNSUPPORTED; it now renders, and
        // every way of not drawing a picture is still an error, never an image: a backend that cannot render
        // (the comparison-only "null" default), a host without D3D12's software adapter, a scene without a camera
        // and no frames to draw in.
        temp_directory scratch("golden_render");
        const std::filesystem::path scenePath = scratch.file("small.scene.json");
        golden_options options = {};
        options.width = 48;
        options.height = 24;
        const bool softwareAdapter = precondition_holds(precondition::SOFTWARE_GPU_ADAPTER);

        SUBCASE("the comparison-only null backend") {
            const result<image> rendered = golden_image::render_headless(scenePath, options);

            CONJURE_CHECK_ERROR(rendered, error_code::INVALID_ARGUMENT);
            REQUIRE_FALSE(rendered.has_value());
            CHECK(rendered.get_error().message().find("'null'") != std::string_view::npos);
            CHECK_FALSE(file_exists(scenePath));   // the scene was never read, let alone written
        }
        // No subcase returns early: doctest finds a subcase only when a run reaches it.
        if (!softwareAdapter) {
            MESSAGE("no D3D12 software adapter on this host; the scenes cannot be rendered here");
            SUBCASE("d3d12 on a host without its software adapter") {
                options.backendName = "d3d12";

                const result<image> rendered = golden_image::render_headless(scenePath, options);

                CHECK_FALSE(rendered.has_value());
                CHECK_FALSE(file_exists(scenePath));
            }
        } else {
            MESSAGE("this host has D3D12's software adapter; the refusal without one cannot be observed here");
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
            SUBCASE("d3d12 and a scene without a camera") {
                CONJURE_REQUIRE_OK(scratch.write_text("small.scene.json", authored_scene_json(false)));
                options.backendName = "d3d12";

                const result<image> rendered = golden_image::render_headless(scenePath, options);

                CONJURE_CHECK_ERROR(rendered, error_code::INVALID_STATE);
                CHECK_FALSE(rendered.has_value());
            }
            SUBCASE("d3d12 and no frames to draw in") {
                CONJURE_REQUIRE_OK(scratch.write_text("small.scene.json", authored_scene_json(true)));
                golden_options quad = quad_render_options(options.width, options.height);
                quad.settleFrames = 0;

                const result<image> rendered = render_quad(scenePath, quad);

                CONJURE_CHECK_ERROR(rendered, error_code::INVALID_STATE);
                CHECK_FALSE(rendered.has_value());
            }
            SUBCASE("d3d12 and a scene file that does not exist") {
                options.backendName = "d3d12";

                const result<image> rendered = golden_image::render_headless(scenePath, options);

                CONJURE_CHECK_ERROR(rendered, error_code::NOT_FOUND);
                CHECK_FALSE(file_exists(scenePath));
            }
#endif
        }
#if !defined(CONJURE_WITH_RENDERER) || !CONJURE_WITH_RENDERER
        SUBCASE("d3d12 in a build without the renderer") {
            options.backendName = "d3d12";

            const result<image> rendered = golden_image::render_headless(scenePath, options);

            CONJURE_CHECK_ERROR(rendered, error_code::UNSUPPORTED);
            CHECK(rendered.get_error().message().find("CONJURE_WITH_RENDERER") != std::string_view::npos);
        }
#endif
    }

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    TEST_CASE("regression - code sweep W5-GOLDEN-NIGHTLY-C render_headless draws a one-quad scene at size [gpu]") {
        // Before W5-GOLDEN-NIGHTLY-C nothing could render a golden image: a headless application drew on the null
        // device only, and render_headless refused every scene.
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER);
        constexpr u32 RENDER_WIDTH = 96;
        constexpr u32 RENDER_HEIGHT = 54;
        temp_directory scratch("golden_quad");
        const std::string sceneJson = authored_scene_json(true);
        golden_options options = quad_render_options(RENDER_WIDTH, RENDER_HEIGHT);
        std::filesystem::path scenePath = scratch.file("quad.scene.json");
        CONJURE_REQUIRE_OK(scratch.write_text("quad.scene.json", sceneJson));
        SUBCASE("an absolute path in an in-memory project") {
        }
        SUBCASE("a project-relative path in a mounted project") {
            CONJURE_REQUIRE_OK(scratch.write_text(
              "project/project.json",
              R"({"schema_version": 1, "name": "golden_quad", "assets_root": "assets"})"
            ));
            CONJURE_REQUIRE_OK(scratch.write_text("project/assets/scenes/quad.scene.json", sceneJson));
            options.projectDirectory = scratch.file("project");
            // Joined with operator/, as a caller would: the native form holds a backslash on Windows, and the
            // path must name the same project file there as on POSIX.
            scenePath = std::filesystem::path("scenes") / "quad.scene.json";
        }
        CAPTURE(scenePath.generic_string());
        const u32 systemRunsBefore = sQuadSystemRuns;

        const result<image> rendered = render_quad(scenePath, options);

        CONJURE_REQUIRE_OK(rendered);
        // The hook's system ran once in each settled frame: the rendering fixture installed it, and the warm-up
        // (which steps no frame) cannot account for a single run.
        CHECK(sQuadSystemRuns - systemRunsBefore == options.settleFrames);
        const image &picture = rendered.value();
        REQUIRE(picture.width() == RENDER_WIDTH);
        REQUIRE(picture.height() == RENDER_HEIGHT);
        const rgba8 centre = picture.pixel(RENDER_WIDTH / 2, RENDER_HEIGHT / 2);
        const rgba8 corner = picture.pixel(1, 1);
        CAPTURE(static_cast<u32>(centre.r));
        CAPTURE(static_cast<u32>(centre.g));
        CAPTURE(static_cast<u32>(centre.b));
        CHECK(std::abs(static_cast<i32>(centre.r) - static_cast<i32>(QUAD_COLOUR.r)) <= 2);
        CHECK(std::abs(static_cast<i32>(centre.g) - static_cast<i32>(QUAD_COLOUR.g)) <= 2);
        CHECK(std::abs(static_cast<i32>(centre.b) - static_cast<i32>(QUAD_COLOUR.b)) <= 2);
        CHECK(centre.a == 255);
        CHECK(corner == BACKGROUND_COLOUR);
    }

    TEST_CASE("golden_image - render_headless draws the ambient-occlusion debug view on request [gpu]") {
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER);
        constexpr u32 RENDER_SIDE = 64;
        temp_directory scratch("golden_quad_ao");
        CONJURE_REQUIRE_OK(scratch.write_text("quad.scene.json", authored_scene_json(true)));
        golden_options options = quad_render_options(RENDER_SIDE, RENDER_SIDE);
        options.aoDebugView = true;

        const result<image> rendered = render_quad(scratch.file("quad.scene.json"), options);

        // The debug view replaces the lit picture, whose centre is the orange quad (red 255, blue 0): what it shows
        // there is the ambient-occlusion term as grey.
        CONJURE_REQUIRE_OK(rendered);
        REQUIRE(rendered->width() == RENDER_SIDE);
        REQUIRE(rendered->height() == RENDER_SIDE);
        const rgba8 centre = rendered->pixel(RENDER_SIDE / 2, RENDER_SIDE / 2);
        CAPTURE(static_cast<u32>(centre.r));
        CAPTURE(static_cast<u32>(centre.g));
        CAPTURE(static_cast<u32>(centre.b));
        CHECK(centre.r == centre.g);
        CHECK(centre.g == centre.b);
        CHECK(centre.a == 255);
    }
#endif
}
