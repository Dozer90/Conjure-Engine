#include "conjure/testing/doctest.h"
#include "conjure/testing/soft_raster.h"
#include "conjure/testing/test_environment.h"
#include "freetype_test_support.h"
#include "text_test_support.h"
#include "ui_paint_support.h"
#include "ui_test_support.h"

#include "conjure/ui/draw_data.h"
#include "conjure/ui/ui_document.h"
#include "conjure/ui/ui_runtime.h"

#include "conjure/core/image.h"
#include "conjure/core/result.h"
#include "conjure/core/vfs/native_file_system.h"
#include "conjure/renderer/jpeg_xl.h"
#include "conjure/renderer/texture_asset.h"
#include "conjure/text/glyph_pool.h"
#include "conjure/text/register.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

// The game UI's CPU goldens of each element kind (docs/design/19_ui_system.md 21.4), of its layout (11.2, 11.4) and of
// its render transforms (11.1) and aspect frame (11.3): a screen of panels, images, labels or buttons, of stacks, of
// grids with a wrap and an overlay, of splits with what clips, of sliced images, and of what is slanted, turned,
// scaled and mirrored, and one that keeps its shape on a wider surface, run through the runtime's frame steps at three
// surfaces with the engine font rasterised by the build's conjure_freetype, drawn by soft_raster over an opaque
// backdrop and compared with a lossless JPEG XL reference in tests/ui/data/ui_golden/<kind>_<width>x<height>.jxl. The
// limits are the widget kit's, fixed here (ui_visual_limits below). --conjure-update-golden writes a reference whose
// pixels differ at all; a failing comparison leaves actual.png and diff.png under <test output>/ui_golden/<name>/.

using namespace conjure;
using namespace conjure::ui;
using namespace conjure::ui::testing;

namespace {

    /// <summary>
    /// The limits every UI golden is compared under (the kit's, 21.4); never retuned to make a run pass.
    /// </summary>
    struct ui_visual_limits {
        u8 channelTolerance = 3;
        u32 maxMismatchedPixels = 64;
        u32 maxCluster = 8;
        f32 maxMeanAbsoluteError = 0.25f;
    };

    constexpr ui_visual_limits UI_VISUAL_LIMITS = {};

    struct ui_visual_comparison {
        bool passed = false;
        bool sameSize = false;
        bool identical = false;
        u32 mismatchedPixels = 0;
        u32 largestCluster = 0;
        f32 meanAbsoluteError = 0.0f;
        std::string message = {};
    };

    // The surfaces each element kind is drawn at: below, at and above the 1920x1080 reference, the last wider.
    struct ui_visual_surface {
        u32 width = 0;
        u32 height = 0;
    };

    constexpr std::array<ui_visual_surface, 3> UI_VISUAL_SURFACES = {{{1280, 720}, {1920, 1080}, {3440, 1440}}};

    constexpr std::array<std::string_view, 10> UI_VISUAL_KINDS = {
      "panel", "image", "label", "button", "stack", "grid", "split", "slice", "transform", "frame"
    };

    // What the HUD is drawn over: an opaque game picture.
    constexpr core::rgba8 UI_VISUAL_BACKDROP = {0x30, 0x38, 0x40, 0xff};

    // soft_raster texture ids: the two test images, and the pool's pages from UI_VISUAL_PAGE_BASE on.
    constexpr u64 UI_VISUAL_BAR_TEXTURE = 1;
    constexpr u64 UI_VISUAL_PORTRAIT_TEXTURE = 2;
    constexpr u64 UI_VISUAL_PAGE_BASE = 0x100;

    // The most frames a screen takes to draw every glyph from the pool (the rasterise budget spreads a cold screen).
    constexpr u32 UI_VISUAL_MAX_FRAMES = 8;

    /// <summary>
    /// The largest 8-connected cluster of set cells in a width x height mask; the mask is cleared on the way.
    /// </summary>
    [[nodiscard]] u32 ui_visual_largest_cluster(std::vector<u8> &mask, u32 width, u32 height) {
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
    /// Compares two images under 'limits'; images of different sizes fail at once. The mean error is over the
    /// colour channels (both images are opaque).
    /// </summary>
    [[nodiscard]] ui_visual_comparison ui_visual_compare(
      const core::image &reference,
      const core::image &actual,
      const ui_visual_limits &limits = UI_VISUAL_LIMITS
    ) {
        ui_visual_comparison verdict = {};
        if (reference.width() != actual.width() || reference.height() != actual.height()) {
            verdict.message = std::format(
              "the reference is {}x{}, the actual image {}x{}",
              reference.width(),
              reference.height(),
              actual.width(),
              actual.height()
            );
            return verdict;
        }
        verdict.sameSize = true;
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
            verdict.largestCluster = ui_visual_largest_cluster(mismatched, reference.width(), reference.height());
        }
        verdict.passed = verdict.mismatchedPixels <= limits.maxMismatchedPixels &&
          verdict.largestCluster <= limits.maxCluster && verdict.meanAbsoluteError <= limits.maxMeanAbsoluteError;
        verdict.message = std::format(
          "{} pixels differ by more than {}/255 (limit {}), the largest cluster of them {} (limit {}), mean absolute "
          "error {:.3f} (limit {:.3f})",
          verdict.mismatchedPixels,
          limits.channelTolerance,
          limits.maxMismatchedPixels,
          verdict.largestCluster,
          limits.maxCluster,
          verdict.meanAbsoluteError,
          limits.maxMeanAbsoluteError
        );
        return verdict;
    }

    /// <summary>
    /// The difference of two images of one size, eight times, opaque: what a failing comparison leaves to look at.
    /// </summary>
    [[nodiscard]] core::image ui_visual_diff(const core::image &reference, const core::image &actual) {
        core::image diff(actual.width(), actual.height());
        const std::span<const std::byte> expected = reference.pixels();
        const std::span<const std::byte> observed = actual.pixels();
        const std::span<std::byte> out = diff.pixels();
        for (usize offset = 0; offset < out.size(); ++offset) {
            const bool alpha = offset % core::image::BYTES_PER_PIXEL == 3;
            const i32 delta = std::abs(
              static_cast<i32>(std::to_integer<u8>(expected[offset])) -
              static_cast<i32>(std::to_integer<u8>(observed[offset]))
            );
            out[offset] = static_cast<std::byte>(alpha ? 255 : std::min(delta * 8, 255));
        }
        return diff;
    }

    [[nodiscard]] core::result<core::image> ui_visual_load_reference(const std::filesystem::path &path) {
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
        if (!renderer::is_jpeg_xl(bytes)) {
            return core::make_error(core::error_code::INVALID_ARGUMENT, "{} is not a JPEG XL file", path.string());
        }
        // The file is tagged sRGB, so the decoder hands its samples over untouched.
        CONJURE_TRY_ASSIGN(
          const renderer::texture_asset decoded,
          renderer::texture_asset::decode(bytes, renderer::texture_colour_space::SRGB, false)
        );
        const renderer::texture_mip &top = decoded.mips().front();
        core::image image(top.width, top.height);
        REQUIRE(top.pixels.size() == image.pixels().size());
        std::copy(top.pixels.begin(), top.pixels.end(), image.pixels().begin());
        return image;
    }

    [[nodiscard]] core::result<void> ui_visual_save_reference(
      const core::image &image,
      const std::filesystem::path &path
    ) {
        renderer::jpeg_xl_encode_options options = {};
        options.lossless = true;
        options.colourSpace = renderer::texture_colour_space::SRGB;
        CONJURE_TRY_ASSIGN(const std::vector<std::byte> encoded, renderer::encode_jpeg_xl(image, options));
        std::ofstream stream(path, std::ios::binary | std::ios::trunc);
        stream.write(reinterpret_cast<const char *>(encoded.data()), static_cast<std::streamsize>(encoded.size()));
        stream.flush();
        if (!stream) {
            return core::make_error(core::error_code::IO_FAILURE, "could not write {}", path.string());
        }
        return core::result<void>::success();
    }

    [[nodiscard]] std::filesystem::path ui_visual_reference_root() {
        return std::filesystem::path(CONJURE_UI_TEST_DATA_DIR) / "ui_golden";
    }

    /// <summary>
    /// Checks 'actual' against the reference 'name' (a CHECK); with --conjure-update-golden a missing, unreadable or
    /// differing reference is written from it instead.
    /// </summary>
    void ui_visual_check_golden(std::string_view name, const core::image &actual) {
        const std::filesystem::path reference = ui_visual_reference_root() / std::format("{}.jxl", name);
        const std::filesystem::path output = conjure::testing::environment().outputRoot / "ui_golden" / name;
        std::error_code ignored = {};
        std::filesystem::remove(output / "actual.png", ignored);
        std::filesystem::remove(output / "diff.png", ignored);

        const core::result<core::image> loaded = ui_visual_load_reference(reference);
        const ui_visual_comparison comparison =
          loaded.has_value() ? ui_visual_compare(loaded.value(), actual) : ui_visual_comparison{};
        if (conjure::testing::environment().updateGoldens && !comparison.identical) {
            CONJURE_CHECK_OK(ui_visual_save_reference(actual, reference));
            MESSAGE("golden reference " << reference.string() << " written from the actual image");
            return;
        }
        if (loaded.has_value() && comparison.passed) {
            return;
        }
        std::filesystem::create_directories(output, ignored);
        CONJURE_CHECK_OK(actual.save_png(output / "actual.png"));
        if (comparison.sameSize) {
            CONJURE_CHECK_OK(ui_visual_diff(loaded.value(), actual).save_png(output / "diff.png"));
        }
        FAIL_CHECK(
          "golden " << reference.string() << ": "
                    << (loaded.has_value() ? comparison.message : loaded.get_error().to_string()) << " (see "
                    << output.string() << ")"
        );
    }

    /// <summary>
    /// An RGBA8 texture held for soft_raster.
    /// </summary>
    struct ui_visual_texture {
        u32 width = 0;
        u32 height = 0;
        std::vector<u8> pixels = {};
    };

    // The HUD bar: a horizontal ramp from red to green over blue.
    [[nodiscard]] ui_visual_texture ui_visual_bar_texture() {
        ui_visual_texture texture = {64, 8, {}};
        for (u32 y = 0; y < texture.height; ++y) {
            for (u32 x = 0; x < texture.width; ++x) {
                const u32 ramp = x * 255 / (texture.width - 1);
                texture.pixels.insert(
                  texture.pixels.end(),
                  {static_cast<u8>(255 - ramp), static_cast<u8>(ramp), static_cast<u8>(y * 32), u8{255}}
                );
            }
        }
        return texture;
    }

    // The portrait: 8-pixel checks of two colours shaded across, inside a transparent 4-pixel border.
    [[nodiscard]] ui_visual_texture ui_visual_portrait_texture() {
        ui_visual_texture texture = {64, 64, {}};
        for (u32 y = 0; y < texture.height; ++y) {
            for (u32 x = 0; x < texture.width; ++x) {
                const bool border = x < 4 || y < 4 || x >= 60 || y >= 60;
                const bool light = ((x / 8) + (y / 8)) % 2 == 0;
                const u32 red = light ? 200 + x / 2 : x * 3;
                const u32 green = light ? 220 : 64 + y * 2;
                const u32 blue = light ? 255 - y : 40;
                const u32 alpha = border ? 0 : 255;
                texture.pixels.insert(
                  texture.pixels.end(),
                  {static_cast<u8>(red), static_cast<u8>(green), static_cast<u8>(blue), static_cast<u8>(alpha)}
                );
            }
        }
        return texture;
    }

    /// <summary>
    /// The engine font (Inter) imported from its own document in the engine content beside the executable.
    /// </summary>
    [[nodiscard]] text::font_family ui_visual_engine_font(text::testing::text_import_fixture &fixture) {
        core::vfs::native_file_system content(CONJURE_TEST_ENGINE_CONTENT_DIRECTORY, true);
        for (const std::string_view file : {"inter.font.json", "Inter-Regular.ttf", "LICENSE.txt"}) {
            core::result<std::vector<std::byte>> bytes = content.read_file(std::format("fonts/inter/{}", file));
            CONJURE_REQUIRE_OK(bytes);
            fixture.write(std::format("assets/fonts/inter/{}", file), bytes.value());
        }
        core::result<assets::import_output> imported =
          fixture.import(text::FONT_IMPORTER_ID, "fonts/inter/inter.font.json");
        CONJURE_REQUIRE_OK(imported);
        REQUIRE(imported.value().assets.size() == 1);
        core::result<text::font_family> family = fixture.load(imported.value().assets[0].payload);
        CONJURE_REQUIRE_OK(family);
        return std::move(family).value();
    }

    /// <summary>
    /// A frame of one element kind's screen on the CPU: the picture and the counters that say it drew whole.
    /// </summary>
    struct ui_visual_frame {
        core::image image = {};
        conjure::testing::raster_stats raster = {};
        text::glyph_pool_stats pool = {};
        u32 textCommands = 0;
        u32 imageCommands = 0;
    };

    /// <summary>
    /// The engine font through conjure_freetype, the two test images, and one runtime per surface.
    /// </summary>
    class ui_visual_rig {
        public:
            text::testing::scoped_freetype_component component = {};
            text::testing::text_import_fixture fontFixture = {};
            ui_import_fixture documents = {};
            test_fonts fonts = {};
            test_images images = {};
            ui_visual_texture bar = ui_visual_bar_texture();
            ui_visual_texture portrait = ui_visual_portrait_texture();

        public:
            ui_visual_rig() {
                fonts.family = ui_visual_engine_font(fontFixture);
                images.known = {
                  {BAR_ID, image_metrics{.width = bar.width, .height = bar.height}},
                  {PORTRAIT_ID, image_metrics{.width = portrait.width, .height = portrait.height}},
                };
            }

        public:
            /// <summary>
            /// The screen of tests/ui/data/ui_golden/<kind>.ui.json shown on a surface, stepped until a frame paints
            /// nothing new (every glyph is in the pool), then drawn over the backdrop.
            /// </summary>
            [[nodiscard]] ui_visual_frame draw(std::string_view kind, const ui_visual_surface &surface) {
                const std::string file = std::format("{}.ui.json", kind);
                const std::string source = read_fixture(std::format("ui_golden/{}", file));
                const assets::imported_asset cooked = documents.cook(file, source);
                core::result<ui_document> document = documents.load<ui_document>(cooked.payload);
                CONJURE_REQUIRE_OK(document);

                ui_runtime runtime(runtime_desc{.images = &images, .fonts = &fonts});
                const math::rect area = {
                  .min = math::vec2(0.0f),
                  .max = math::vec2(static_cast<f32>(surface.width), static_cast<f32>(surface.height)),
                };
                runtime.set_surface(GAME_CONTEXT, area);
                const core::result<instance_handle> screen = runtime.create_instance(GAME_CONTEXT, document.value());
                CONJURE_REQUIRE_OK(screen);
                CONJURE_REQUIRE_OK(runtime.show_screen(screen.value()));
                runtime.publish(1);
                runtime.update(0.0f);
                bool settled = false;
                for (u32 frame = 0; frame < UI_VISUAL_MAX_FRAMES && !settled; ++frame) {
                    const u64 paints = runtime.counters().paintsRun;
                    runtime.publish(frame + 2);
                    runtime.update(0.0f);
                    settled = runtime.counters().paintsRun == paints;
                }
                REQUIRE_MESSAGE(settled, "the screen still drew stand-in glyphs after " << UI_VISUAL_MAX_FRAMES
                                                                                       << " frames");

                const draw_data *painted = runtime.draw_data_of(GAME_CONTEXT);
                REQUIRE(painted != nullptr);
                REQUIRE_FALSE(painted->empty());
                ui_visual_frame out = {};
                out.pool = runtime.glyph_pool().stats();
                const conjure::testing::raster_draw_list list = to_raster(*painted, out);

                conjure::testing::soft_raster raster(surface.width, surface.height);
                raster.add_texture({UI_VISUAL_BAR_TEXTURE, bar.width, bar.height, bar.pixels.data()});
                raster.add_texture(
                  {UI_VISUAL_PORTRAIT_TEXTURE, portrait.width, portrait.height, portrait.pixels.data()}
                );
                const text::glyph_pool &pool = runtime.glyph_pool();
                for (u32 page = 0; page < pool.page_count(); ++page) {
                    raster.add_texture({
                      UI_VISUAL_PAGE_BASE + page,
                      text::GLYPH_POOL_PAGE_SIZE,
                      text::GLYPH_POOL_PAGE_SIZE,
                      pool.page_pixels(static_cast<u16>(page)).data(),
                      conjure::testing::raster_texture_format::R8,
                    });
                }
                raster.clear(UI_VISUAL_BACKDROP);
                out.raster = raster.draw(list);
                out.image = raster.to_image();
                return out;
            }

        private:
            /// <summary>
            /// The draw data as soft_raster's list: the vertices as they are, each command's material and texture.
            /// </summary>
            [[nodiscard]] static conjure::testing::raster_draw_list to_raster(
              const draw_data &data,
              ui_visual_frame &out
            ) {
                conjure::testing::raster_draw_list list = {};
                for (const draw_vertex &vertex : data.vertices) {
                    list.vertices.push_back(
                      {vertex.position.x, vertex.position.y, vertex.uv.x, vertex.uv.y, vertex.colour}
                    );
                }
                list.indices = data.indices;
                for (const draw_command &command : data.commands) {
                    conjure::testing::raster_command converted = {
                      .clip = {command.clip.min.x, command.clip.min.y, command.clip.max.x, command.clip.max.y},
                      .firstIndex = command.firstIndex,
                      .indexCount = command.indexCount,
                    };
                    switch (command.material) {
                        case draw_material::SOLID:
                            converted.material = conjure::testing::raster_material::SOLID;
                            break;
                        case draw_material::IMAGE:
                            converted.material = conjure::testing::raster_material::TEXTURE;
                            converted.texture = command.texture == BAR_ID ? UI_VISUAL_BAR_TEXTURE
                                                                          : UI_VISUAL_PORTRAIT_TEXTURE;
                            CHECK((command.texture == BAR_ID || command.texture == PORTRAIT_ID));
                            ++out.imageCommands;
                            break;
                        case draw_material::COVERAGE_TEXT:
                            converted.material = conjure::testing::raster_material::COVERAGE;
                            converted.texture = UI_VISUAL_PAGE_BASE + command.glyphs.page;
                            CHECK(command.glyphs.from == glyph_page_ref::source::DYNAMIC_POOL);
                            ++out.textCommands;
                            break;
                        case draw_material::SDF_TEXT:
                            FAIL_CHECK("the engine font is DYNAMIC: nothing draws SDF_TEXT");
                            break;
                    }
                    list.commands.push_back(converted);
                }
                return list;
            }
    };

    /// <summary>
    /// Draws one element kind at every surface and checks each picture against its reference.
    /// </summary>
    void ui_visual_check_kind(std::string_view kind) {
        ui_visual_rig rig = {};
        for (const ui_visual_surface &surface : UI_VISUAL_SURFACES) {
            const std::string name = std::format("{}_{}x{}", kind, surface.width, surface.height);
            CAPTURE(name);
            const ui_visual_frame frame = rig.draw(kind, surface);
            CHECK(frame.raster.commands > 0);
            CHECK(frame.raster.unknownTextures == 0);
            CHECK(frame.raster.outOfRangeTriangles == 0);
            CHECK(frame.raster.rejectedCommands == 0);
            CHECK(frame.pool.fullPoolTofu == 0);
            if (kind != "panel" && kind != "image" && kind != "slice") {
                CHECK(frame.textCommands > 0);
            }
            if (kind != "panel" && kind != "label" && kind != "button") {
                CHECK(frame.imageCommands > 0);
            }
            ui_visual_check_golden(name, frame.image);
        }
    }

    [[nodiscard]] core::image ui_visual_flat(u32 width, u32 height, core::rgba8 colour) {
        core::image image(width, height);
        for (u32 y = 0; y < height; ++y) {
            for (u32 x = 0; x < width; ++x) {
                image.set_pixel(x, y, colour);
            }
        }
        return image;
    }
}

TEST_SUITE("ui/visual") {

    TEST_CASE("ui_visual - the limits pass at each bound and fail one past it, a cluster, a crowd or a shifted fill") {
        const core::rgba8 grey = {100, 100, 100, 255};
        const core::image reference = ui_visual_flat(64, 64, grey);

        core::image within = reference;
        within.set_pixel(3, 3, {103, 97, 100, 255});
        CHECK(ui_visual_compare(reference, within).passed);
        CHECK(ui_visual_compare(reference, within).mismatchedPixels == 0);

        // Eight lone pixels far past the tolerance: scattered, so they pass.
        core::image scattered = reference;
        for (u32 index = 0; index < 8; ++index) {
            scattered.set_pixel(index * 7, index * 7, {255, 0, 0, 255});
        }
        const ui_visual_comparison spread = ui_visual_compare(reference, scattered);
        CHECK(spread.passed);
        CHECK(spread.mismatchedPixels == 8);
        CHECK(spread.largestCluster == 1);

        // Nine touching pixels (a 3x3 block) are one cluster past 8.
        core::image cluster = reference;
        for (u32 y = 10; y < 13; ++y) {
            for (u32 x = 10; x < 13; ++x) {
                cluster.set_pixel(x, y, {110, 100, 100, 255});
            }
        }
        const ui_visual_comparison block = ui_visual_compare(reference, cluster);
        CHECK_FALSE(block.passed);
        CHECK(block.largestCluster == 9);

        // 65 lone pixels: more than 64 past the tolerance.
        core::image crowd = reference;
        for (u32 index = 0; index < 65; ++index) {
            crowd.set_pixel((index % 13) * 4 + 1, (index / 13) * 4 + 1, {104, 100, 100, 255});
        }
        const ui_visual_comparison many = ui_visual_compare(reference, crowd);
        CHECK(many.largestCluster == 1);
        CHECK(many.mismatchedPixels == 65);
        CHECK_FALSE(many.passed);

        // Exactly 64 lone pixels: at the limit, so they pass.
        core::image atCount = reference;
        for (u32 index = 0; index < 64; ++index) {
            atCount.set_pixel((index % 8) * 4 + 1, (index / 8) * 4 + 1, {104, 100, 100, 255});
        }
        const ui_visual_comparison sixtyFour = ui_visual_compare(reference, atCount);
        CHECK(sixtyFour.mismatchedPixels == 64);
        CHECK(sixtyFour.largestCluster == 1);
        CHECK(sixtyFour.passed);

        // Eight touching pixels (a 4x2 block): a cluster at the limit, so it passes.
        core::image atCluster = reference;
        for (u32 y = 40; y < 42; ++y) {
            for (u32 x = 40; x < 44; ++x) {
                atCluster.set_pixel(x, y, {110, 100, 100, 255});
            }
        }
        const ui_visual_comparison eight = ui_visual_compare(reference, atCluster);
        CHECK(eight.largestCluster == 8);
        CHECK(eight.passed);

        // Nine pixels touching only at their corners: one cluster, because clusters are 8-connected.
        core::image diagonal = reference;
        for (u32 index = 20; index < 29; ++index) {
            diagonal.set_pixel(index, index, {110, 100, 100, 255});
        }
        const ui_visual_comparison chain = ui_visual_compare(reference, diagonal);
        CHECK(chain.largestCluster == 9);
        CHECK_FALSE(chain.passed);

        // A quarter of the pixels one step off in each colour: a mean error of exactly 0.25 passes, one more fails.
        core::image quarter = reference;
        for (u32 y = 0; y < 16; ++y) {
            for (u32 x = 0; x < 64; ++x) {
                quarter.set_pixel(x, y, {101, 101, 101, 255});
            }
        }
        const ui_visual_comparison atMean = ui_visual_compare(reference, quarter);
        CHECK(atMean.mismatchedPixels == 0);
        CHECK(atMean.meanAbsoluteError == 0.25f);
        CHECK(atMean.passed);
        quarter.set_pixel(0, 16, {101, 101, 101, 255});
        const ui_visual_comparison pastMean = ui_visual_compare(reference, quarter);
        CHECK(pastMean.meanAbsoluteError > 0.25f);
        CHECK_FALSE(pastMean.passed);

        // A whole fill one step off: within the tolerance everywhere, but the mean error is 1.
        const ui_visual_comparison shifted = ui_visual_compare(reference, ui_visual_flat(64, 64, {101, 101, 101, 255}));
        CHECK(shifted.mismatchedPixels == 0);
        CHECK_FALSE(shifted.passed);

        CHECK_FALSE(ui_visual_compare(reference, ui_visual_flat(64, 63, grey)).passed);
        CHECK(ui_visual_compare(reference, reference).identical);
    }

    TEST_CASE("ui_visual - panels match their references at three surfaces") {
        ui_visual_check_kind("panel");
    }

    TEST_CASE("ui_visual - images match their references at three surfaces") {
        ui_visual_check_kind("image");
    }

    TEST_CASE("ui_visual - labels in the engine font match their references at three surfaces") {
        ui_visual_check_kind("label");
    }

    TEST_CASE("ui_visual - buttons match their references at three surfaces") {
        ui_visual_check_kind("button");
    }

    TEST_CASE("ui_visual - stacks match their references at three surfaces") {
        ui_visual_check_kind("stack");
    }

    TEST_CASE("ui_visual - grids, a wrap and an overlay match their references at three surfaces") {
        ui_visual_check_kind("grid");
    }

    TEST_CASE("ui_visual - splits, a scroll view and clips match their references at three surfaces") {
        ui_visual_check_kind("split");
    }

    TEST_CASE("ui_visual - sliced images match their references at three surfaces") {
        ui_visual_check_kind("slice");
    }

    TEST_CASE("ui_visual - slanted, turned, scaled and mirrored elements match their references at three surfaces") {
        ui_visual_check_kind("transform");
    }

    TEST_CASE("ui_visual - a screen in an aspect frame over a full-bleed background matches at three surfaces") {
        ui_visual_check_kind("frame");
    }

    TEST_CASE("ui_visual - the reference folder holds exactly the element goldens") {
        std::vector<std::string> expected = {};
        for (const std::string_view kind : UI_VISUAL_KINDS) {
            expected.push_back(std::format("{}.ui.json", kind));
            for (const ui_visual_surface &surface : UI_VISUAL_SURFACES) {
                expected.push_back(std::format("{}_{}x{}.jxl", kind, surface.width, surface.height));
            }
        }
        std::sort(expected.begin(), expected.end());

        std::vector<std::string> found = {};
        for (const std::filesystem::directory_entry &entry :
             std::filesystem::directory_iterator(ui_visual_reference_root())) {
            if (entry.is_regular_file()) {
                found.push_back(entry.path().filename().string());
            }
        }
        std::sort(found.begin(), found.end());
        CHECK(found == expected);
    }
}
