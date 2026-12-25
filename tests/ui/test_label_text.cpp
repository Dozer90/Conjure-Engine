#include "conjure/testing/allocation_scope.h"
#include "conjure/testing/doctest.h"
#include "conjure/testing/log_capture.h"
#include "conjure/testing/truetype_builder.h"
#include "text_test_support.h"
#include "ui_paint_support.h"

#include "conjure/ui/draw_data.h"
#include "ui/paint.h"

#include "conjure/core/log.h"
#include "conjure/text/glyph_atlas.h"
#include "conjure/text/glyph_pool.h"

#include <cmath>
#include <cstring>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// What a label draws by its family's render mode (docs/design/19_ui_system.md 12.1.7, 13.1, 13.3): SDF text from the
// family's own pages with the edge gain of its size, RASTER text from its nearest bucket's coverage, a size with no
// bucket reported once, and neither asking the DYNAMIC pool for a glyph. Quads merge only with an equal effect, and
// what has none (boxes, images, DYNAMIC text) paints the same bytes as before there were effects. Text of several
// lines, and none in a box 0 wide. The rest of DYNAMIC text is test_paint.cpp's.

using namespace conjure;
using namespace conjure::ui;
using namespace conjure::ui::testing;

namespace {

    constexpr std::string_view LABEL_TEST_RASTER =
      R"("render": {"mode": "RASTER", "raster": {"sizes": [11, 20], "scales": [1]}, "subpixelBelowPx": 16})";
    constexpr std::string_view LABEL_TEST_SDF =
      R"("render": {"mode": "SDF", "sdf": {"bakeEmPx": 40, "spreadPx": 8}})";

    // A label 'text' of 'size' pixels at 'x', 10, in the project's UI font.
    [[nodiscard]] std::string label_test_node(u32 id, std::string_view text, f32 size, f32 x = 10.0f) {
        return "{\"id\": " + std::to_string(id) + R"(, "type": "label", "name": "L)" + std::to_string(id) +
          R"(", "text": ")" + std::string(text) + R"(", "font": "assets://fonts/ui.font.json", "size": )" +
          std::to_string(size) + R"(, "layout": {"pivot": [0, 0], "x": {"anchor": 0, "position": )" +
          std::to_string(x) + R"(}, "y": {"anchor": 0, "position": 10}}})";
    }

    // Gives the rig's labels a family with these document members, baked by the rig's fake rasteriser.
    void label_test_family(paint_rig &rig, std::string_view members) {
        text::testing::text_import_fixture fixture = {};
        rig.fonts.family = fixture.family_of(conjure::testing::make_ligature_font(), members);
    }

    constexpr assets::asset_id LABEL_TEST_FALLBACK_ID(0x5A, 0x01);

    // A family of the test font with U+0416 as well, loaded from LABEL_TEST_FALLBACK_ID, with these document members.
    [[nodiscard]] text::font_family label_test_fallback(std::string_view members) {
        conjure::testing::ligature_font_options options = {};
        options.extraGlyphs = 1;
        options.extraGlyphsInked = true;
        options.extraCharacters = {{u'\u0416', conjure::testing::glyph_id(conjure::testing::ligature_glyph::COUNT)}};
        text::testing::text_import_fixture fixture = {};
        const text::font_family family = fixture.family_of(conjure::testing::make_ligature_font(options), members);
        return text::testing::edited_family(family, [](text::detail::font_family_data &data) {
            data.document = LABEL_TEST_FALLBACK_ID;
        });
    }

    // The image of a character of the rig's family at a size.
    [[nodiscard]] text::glyph_placement label_test_image(
      const paint_rig &rig,
      char32_t character,
      f32 sizePx,
      u8 phase = 0
    ) {
        const text::glyph_atlas atlas(rig.fonts.family);
        const std::optional<text::glyph_placement> place =
          atlas.find(atlas.size_at(sizePx), rig.fonts.family.glyph_for(character), phase);
        REQUIRE(place.has_value());
        return *place;
    }

    // The quad samples exactly the image's rectangle of its page.
    void label_test_check_uv(const paint_rig &rig, u32 firstIndex, const text::glyph_placement &image) {
        const f32 pageSize = static_cast<f32>(text::glyph_atlas(rig.fonts.family).page_size());
        const math::rect uv = rig.quad_uv(firstIndex);
        CHECK(uv.min.x * pageSize == doctest::Approx(image.x));
        CHECK(uv.min.y * pageSize == doctest::Approx(image.y));
        CHECK(uv.width() * pageSize == doctest::Approx(image.width));
        CHECK(uv.height() * pageSize == doctest::Approx(image.height));
    }

    // Appends a quad's four vertices as paint writes them for a material without effects.
    void label_test_expect_quad(
      std::vector<draw_vertex> &vertices,
      const math::rect &rect,
      const math::rect &uv,
      u32 colour
    ) {
        vertices.push_back({.position = {rect.min.x, rect.min.y}, .uv = {uv.min.x, uv.min.y}, .colour = colour});
        vertices.push_back({.position = {rect.max.x, rect.min.y}, .uv = {uv.max.x, uv.min.y}, .colour = colour});
        vertices.push_back({.position = {rect.max.x, rect.max.y}, .uv = {uv.max.x, uv.max.y}, .colour = colour});
        vertices.push_back({.position = {rect.min.x, rect.max.y}, .uv = {uv.min.x, uv.max.y}, .colour = colour});
    }
}

TEST_SUITE("ui/label_text") {

    TEST_CASE("label - SDF text draws scaled images of its family's pages with the edge gain of its size") {
        paint_rig rig = {};
        label_test_family(rig, LABEL_TEST_SDF);
        detail::element_tree &tree = rig.show(screen_json(label_test_node(2, "a0 x", 20.0f)));
        rig.frame();

        CHECK(rig.quads_of(draw_material::COVERAGE_TEXT) == 0);
        const std::vector<draw_command> commands = rig.commands_of(draw_material::SDF_TEXT);
        REQUIRE(commands.size() == 1);
        const draw_command &command = commands[0];
        CHECK(command.indexCount == 3 * 6);
        CHECK(command.glyphs.from == glyph_page_ref::source::FONT_PAGE);
        CHECK(command.glyphs.font == FONT_ID);
        CHECK(command.glyphs.family == rig.fonts.family.identity());
        CHECK(command.glyphs.page == 0);

        // 20 px from an em of 40 px: half size, and a spread of 4 target pixels over 128 steps.
        REQUIRE(rig.out.effects.size() == 1);
        REQUIRE(command.effect == 0);
        CHECK(rig.out.effects[0].softness == 1.0f);
        CHECK(rig.out.effects[0].edgeGain == doctest::Approx(4.0f / 128.0f));
        const text::glyph_placement image = label_test_image(rig, U'a', 20.0f);
        label_test_check_uv(rig, command.firstIndex, image);
        const math::rect quad = rig.quad_rect(command.firstIndex);
        CHECK(quad.width() == doctest::Approx(image.width * 0.5f));
        CHECK(quad.height() == doctest::Approx(image.height * 0.5f));
        CHECK(quad.min.x == doctest::Approx(std::round(tree.elements()[1].rect.min.x) + image.bearingX * 0.5f));

        // Nothing went through the pool.
        CHECK(rig.pool.stats() == text::glyph_pool_stats{});
        CHECK(rig.pool.page_count() == 0);
    }

    TEST_CASE("label - SDF labels of one size share an effect and a command, and another size has its own") {
        paint_rig rig = {};
        label_test_family(rig, LABEL_TEST_SDF);
        const std::string nodes = label_test_node(2, "a", 20.0f) + ", " + label_test_node(3, "0", 20.0f, 100.0f) +
          ", " + label_test_node(4, "x", 40.0f, 200.0f) + ", " + label_test_node(5, "a", 20.0f, 300.0f);
        static_cast<void>(rig.show(screen_json(nodes)));
        rig.frame();

        REQUIRE(rig.out.effects.size() == 2);
        const std::vector<draw_command> commands = rig.commands_of(draw_material::SDF_TEXT);
        REQUIRE(commands.size() == 3);
        CHECK(commands[0].indexCount == 12);
        CHECK(commands[0].effect == 0);
        CHECK(commands[1].effect == 1);
        CHECK(commands[2].effect == 0);
        for (const draw_command &command : commands) {
            for (u32 index = command.firstIndex; index < command.firstIndex + command.indexCount; ++index) {
                CHECK(rig.out.vertices[rig.out.indices[index]].params == draw_vertex_params(command.effect));
            }
        }
    }

    TEST_CASE("draw_writer - quads merge while their effects are equal, and a different effect starts a command") {
        draw_data out = {};
        const math::rect clip = {.min = {0.0f, 0.0f}, .max = {100.0f, 100.0f}};
        detail::draw_writer writer(out, clip);
        const text_effect soft = {.softness = 2.0f, .edgeGain = 0.25f};
        const text_effect softToo = soft;
        const text_effect sharp = {.softness = 1.0f, .edgeGain = 0.5f};
        const math::rect box = {.min = {0.0f, 0.0f}, .max = {10.0f, 10.0f}};
        for (const text_effect *effect : {&soft, &softToo, &sharp, &soft}) {
            writer.quad(box, {}, 0xFFFFFFFFu, draw_material::SDF_TEXT, {}, {}, effect);
        }

        REQUIRE(out.effects.size() == 2);
        CHECK(out.effects[0] == soft);
        CHECK(out.effects[1] == sharp);
        REQUIRE(out.commands.size() == 3);
        CHECK(out.commands[0].indexCount == 12);
        CHECK(out.commands[0].effect == 0);
        CHECK(out.commands[1].indexCount == 6);
        CHECK(out.commands[1].effect == 1);
        CHECK(out.commands[2].indexCount == 6);
        CHECK(out.commands[2].effect == 0);

        // A full list takes no more: the last effect stands in.
        out.clear();
        out.effects.resize(detail::MAX_TEXT_EFFECTS, sharp);
        writer.quad(box, {}, 0xFFFFFFFFu, draw_material::SDF_TEXT, {}, {}, &soft);
        CHECK(out.effects.size() == detail::MAX_TEXT_EFFECTS);
        REQUIRE(out.commands.size() == 1);
        CHECK(out.commands[0].effect == detail::MAX_TEXT_EFFECTS - 1);
        CHECK(out.vertices[0].params == draw_vertex_params(static_cast<u16>(detail::MAX_TEXT_EFFECTS - 1)));
    }

    TEST_CASE("label - a panel, an image and DYNAMIC text paint the bytes they painted before text had effects") {
        paint_rig rig = {};
        const std::string nodes =
          fixed_node(2, "panel", {5.0f, 6.0f, 30.0f, 40.0f}, R"("colour": [1, 0, 0, 1])") + ", " +
          fixed_node(3, "image", {50.0f, 60.0f, 64.0f, 32.0f}, R"("image": "assets://ui/bar.png")") + ", " +
          label_test_node(4, "a", 30.0f, 200.0f);
        detail::element_tree &tree = rig.show(screen_json(nodes));
        rig.frame();

        // Every byte written out by hand, but for where the pool put the letter.
        const text::font_family &family = rig.fonts.family;
        const text::glyph_key key = {
          .family = family.identity(),
          .sizeQuarterPx = 120,
          .glyph = family.glyph_for(U'a'),
        };
        const text::glyph_lookup letter = rig.pool.lookup(family, key);
        REQUIRE(letter.status == text::glyph_lookup_status::CACHED);
        const text::glyph_placement &place = letter.placement;
        const core::result<text::text_metrics> metrics =
          text::measure(rig.layouts, {.text = "a", .style = {.family = family, .sizePx = 30.0f}});
        REQUIRE(metrics.has_value());
        const f32 top = std::round(std::round(tree.elements()[3].rect.min.y) + metrics.value().baseline) -
          static_cast<f32>(place.bearingY);
        const f32 left = 200.0f + static_cast<f32>(place.bearingX);
        constexpr f32 PAGE = static_cast<f32>(text::GLYPH_POOL_PAGE_SIZE);
        const math::rect letterRect = {
          .min = {left, top},
          .max = {left + static_cast<f32>(place.width), top + static_cast<f32>(place.height)},
        };
        const math::rect letterUv = {
          .min = {static_cast<f32>(place.x) / PAGE, static_cast<f32>(place.y) / PAGE},
          .max = {
            static_cast<f32>(place.x + place.width) / PAGE,
            static_cast<f32>(place.y + place.height) / PAGE
          },
        };
        std::vector<draw_vertex> vertices = {};
        label_test_expect_quad(vertices, {.min = {5.0f, 6.0f}, .max = {35.0f, 46.0f}}, {}, 0xFF0000FFu);
        label_test_expect_quad(
          vertices,
          {.min = {50.0f, 60.0f}, .max = {114.0f, 92.0f}},
          {.min = {0.0f, 0.0f}, .max = {1.0f, 1.0f}},
          0xFFFFFFFFu
        );
        label_test_expect_quad(vertices, letterRect, letterUv, 0xFFFFFFFFu);
        REQUIRE(rig.out.vertices.size() == vertices.size());
        CHECK(std::memcmp(rig.out.vertices.data(), vertices.data(), vertices.size() * sizeof(draw_vertex)) == 0);
        CHECK(rig.out.indices == std::vector<u32>{0, 1, 2, 0, 2, 3, 4, 5, 6, 4, 6, 7, 8, 9, 10, 8, 10, 11});
        CHECK(rig.out.effects.empty());

        REQUIRE(rig.out.commands.size() == 3);
        const math::rect surface = {.min = {0.0f, 0.0f}, .max = {1920.0f, 1080.0f}};
        for (u32 index = 0; index < 3; ++index) {
            const draw_command &command = rig.out.commands[index];
            CAPTURE(index);
            CHECK(command.clip == surface);
            CHECK(command.firstIndex == index * 6);
            CHECK(command.indexCount == 6);
            CHECK(command.effect == 0);
            CHECK(command.texture == (index == 1 ? assets::asset_id(BAR_ID) : assets::asset_id{}));
        }
        CHECK(rig.out.commands[0].material == draw_material::SOLID);
        CHECK(rig.out.commands[0].glyphs == glyph_page_ref{});
        CHECK(rig.out.commands[1].material == draw_material::IMAGE);
        CHECK(rig.out.commands[1].glyphs == glyph_page_ref{});
        CHECK(rig.out.commands[2].material == draw_material::COVERAGE_TEXT);
        const glyph_page_ref letterPage = {.page = place.page, .from = glyph_page_ref::source::DYNAMIC_POOL};
        CHECK(rig.out.commands[2].glyphs == letterPage);
    }

    TEST_CASE("label - RASTER text at a baked size draws its bucket's images unscaled on the pixel grid") {
        paint_rig rig = {};
        label_test_family(rig, LABEL_TEST_RASTER);
        const conjure::testing::log_capture logs = {};
        static_cast<void>(rig.show(screen_json(label_test_node(2, "a", 20.0f))));
        rig.frame();

        CHECK(rig.quads_of(draw_material::SDF_TEXT) == 0);
        CHECK(rig.out.effects.empty());
        const std::vector<draw_command> commands = rig.commands_of(draw_material::COVERAGE_TEXT);
        REQUIRE(commands.size() == 1);
        CHECK(commands[0].glyphs.from == glyph_page_ref::source::FONT_PAGE);
        CHECK(commands[0].glyphs.font == FONT_ID);
        const text::glyph_placement image = label_test_image(rig, U'a', 20.0f);
        label_test_check_uv(rig, commands[0].firstIndex, image);
        const math::rect quad = rig.quad_rect(commands[0].firstIndex);
        CHECK(quad.width() == static_cast<f32>(image.width));
        CHECK(quad.height() == static_cast<f32>(image.height));
        CHECK(quad.min.x == std::round(quad.min.x));
        CHECK(quad.min.y == std::round(quad.min.y));
        CHECK(rig.pool.stats() == text::glyph_pool_stats{});
        CHECK(logs.count(core::log_level::WARN) == 0);
    }

    TEST_CASE("label - a pixel font at twice its baked size samples nearest on the pixel grid, and between sizes not") {
        paint_rig rig = {};
        label_test_family(
          rig,
          R"("render": {"mode": "RASTER", "raster": {"sizes": [10], "scales": [1], "antialias": false}})"
        );
        // The labels stand at a fraction of a pixel, and the second is one and a half times the baked size.
        static_cast<void>(rig.show(screen_json(
          label_test_node(2, "a0", 20.0f, 10.4f) + ", " + label_test_node(3, "a0", 15.0f, 100.4f)
        )));
        rig.frame();

        // The two do not merge into one command, which has one sampler.
        const std::vector<draw_command> commands = rig.commands_of(draw_material::COVERAGE_TEXT);
        REQUIRE(commands.size() == 2);
        CHECK(commands[0].glyphs.nearest);
        CHECK_FALSE(commands[1].glyphs.nearest);
        const text::glyph_placement image = label_test_image(rig, U'a', 20.0f);
        label_test_check_uv(rig, commands[0].firstIndex, image);
        for (const u32 firstIndex : {commands[0].firstIndex, commands[0].firstIndex + 6}) {
            const math::rect quad = rig.quad_rect(firstIndex);
            CHECK(quad.min.x == std::round(quad.min.x));
            CHECK(quad.min.y == std::round(quad.min.y));
        }
        const math::rect quad = rig.quad_rect(commands[0].firstIndex);
        CHECK(quad.width() == 2.0f * static_cast<f32>(image.width));
        CHECK(quad.height() == 2.0f * static_cast<f32>(image.height));
    }

    TEST_CASE("label - RASTER text below the subpixel size draws the phase of its pen's quarter pixel") {
        paint_rig rig = {};
        label_test_family(rig, LABEL_TEST_RASTER);
        // The second glyph's pen is a cell of 0.6 em further, so at 11 px it falls between pixels.
        static_cast<void>(rig.show(screen_json(label_test_node(2, "ax", 11.0f))));
        rig.frame();

        const std::vector<draw_command> commands = rig.commands_of(draw_material::COVERAGE_TEXT);
        REQUIRE(commands.size() == 1);
        REQUIRE(commands[0].indexCount == 2 * 6);
        const text::font_family &family = rig.fonts.family;
        const f32 pen = 11.0f * static_cast<f32>(family.advance(family.glyph_for(U'a'))) / family.units_per_em();
        const f32 fraction = pen - std::floor(pen);
        REQUIRE(fraction >= 0.125f);
        REQUIRE(fraction < 0.875f);
        const u8 phase = static_cast<u8>(std::lround(fraction * 4.0f));
        const text::glyph_placement image = label_test_image(rig, U'x', 11.0f, phase);
        CHECK(image != label_test_image(rig, U'x', 11.0f));
        label_test_check_uv(rig, commands[0].firstIndex + 6, image);
        const f32 left = 10.0f + std::floor(pen) + static_cast<f32>(image.bearingX);
        CHECK(rig.quad_rect(commands[0].firstIndex + 6).min.x == doctest::Approx(left));
    }

    TEST_CASE("label - RASTER text between two buckets is scaled down from the larger, and the miss warns once") {
        paint_rig rig = {};
        label_test_family(rig, LABEL_TEST_RASTER);
        const conjure::testing::log_capture logs = {};
        static_cast<void>(rig.show(screen_json(label_test_node(2, "a0", 15.0f))));
        rig.frame();

        const std::vector<draw_command> commands = rig.commands_of(draw_material::COVERAGE_TEXT);
        REQUIRE(commands.size() == 1);
        const text::glyph_placement image = label_test_image(rig, U'a', 20.0f);
        label_test_check_uv(rig, commands[0].firstIndex, image);
        CHECK(rig.quad_rect(commands[0].firstIndex).width() == doctest::Approx(image.width * 0.75f));
        CHECK(rig.pool.stats().rasterScaleMisses == 1);
        CHECK(logs.contains(core::log_level::WARN, "RASTER_SCALE_MISS") == (text::testing::reports(1) == 1));

        rig.frame();
        rig.frame();
        CHECK(rig.pool.stats().rasterScaleMisses == 3);
        CHECK(logs.count(core::log_level::WARN) == text::testing::reports(1));
    }

    TEST_CASE("label - a baked family draws the tofu box for a character it lacks or could not bake, whether or not it "
              "holds its font's own missing glyph") {
        for (const bool missingBaked : {true, false}) {
            CAPTURE(missingBaked);
            paint_rig rig = {};
            label_test_family(rig, LABEL_TEST_SDF);
            if (!missingBaked) {
                rig.fonts.family = text::testing::edited_family(
                  rig.fonts.family,
                  [](text::detail::font_family_data &data) {
                      std::erase_if(data.atlas.images, [](const text::detail::font_atlas_image &image) {
                          return image.key.glyph == 0;
                      });
                  }
                );
            }
            // 'Z' is not in the font, and the rasteriser refused '!' at the import: a box of four sides for each.
            static_cast<void>(rig.show(screen_json(label_test_node(2, "a Z!", 20.0f))));
            rig.frame();
            CHECK(rig.quads_of(draw_material::SDF_TEXT) == 1);
            CHECK(rig.quads_of(draw_material::SOLID) == 8);
        }
    }

    TEST_CASE("label - a character whose image the family's pages do not hold draws the tofu box") {
        paint_rig rig = {};
        label_test_family(rig, LABEL_TEST_SDF);
        rig.fonts.family = text::testing::edited_family(rig.fonts.family, [](text::detail::font_family_data &data) {
            std::erase_if(data.atlas.images, [](const text::detail::font_atlas_image &image) {
                return image.key.glyph != 0;
            });
        });
        static_cast<void>(rig.show(screen_json(label_test_node(2, "a", 20.0f))));
        rig.frame();
        CHECK(rig.quads_of(draw_material::SDF_TEXT) == 0);
        CHECK(rig.quads_of(draw_material::SOLID) == 4);
    }

    TEST_CASE("label - a missing glyph without ink draws the tofu box, and any other glyph without ink nothing") {
        paint_rig rig = {};
        label_test_family(rig, LABEL_TEST_SDF);
        rig.fonts.family = text::testing::edited_family(rig.fonts.family, [](text::detail::font_family_data &data) {
            for (text::detail::font_atlas_image &image : data.atlas.images) {
                image.placement = image.key.glyph == 0 ? text::glyph_placement{} : image.placement;
            }
        });
        // ' ' has no ink either.
        static_cast<void>(rig.show(screen_json(label_test_node(2, "Z Z", 20.0f))));
        rig.frame();
        CHECK(rig.quads_of(draw_material::SDF_TEXT) == 0);
        CHECK(rig.quads_of(draw_material::SOLID) == 8);
    }

    TEST_CASE("label - prewarming a hidden label asks the pool for no image of a character its fonts lack") {
        // The glyphs a label of 'text' has rasterised ahead of its first paint.
        const auto prewarmed = [](std::string_view text) -> u64 {
            paint_rig rig = {};
            const detail::element_tree &tree = rig.show(screen_json(label_test_node(2, text, 20.0f)));
            const detail::paint_services services = {.layouts = &rig.layouts, .pool = &rig.pool, .fonts = &rig.fonts};
            std::vector<text::font_family> families = {};
            rig.pool.begin_frame();
            detail::prewarm_labels(tree, false, 1.0f, services, families);
            rig.pool.start_prewarm(nullptr);
            rig.pool.begin_frame();
            return rig.pool.stats().glyphsPrewarmed;
        };
        const u64 known = prewarmed("a");
        CHECK(known > 0);
        CHECK(prewarmed("Z") == 0);
        CHECK(prewarmed("aZ") == known);
    }

    TEST_CASE("label - a run of an SDF font and a DYNAMIC fallback paints in text order, a command for each stretch") {
        paint_rig rig = {};
        label_test_family(rig, LABEL_TEST_SDF);
        const text::font_family fallback = label_test_fallback({});
        rig.fonts.family = text::testing::with_chain(rig.fonts.family, {fallback});
        static_cast<void>(rig.show(screen_json(label_test_node(2, "aa\\u0416\\u0416a", 20.0f))));
        rig.frame();

        REQUIRE(rig.out.commands.size() == 3);
        const draw_command &before = rig.out.commands[0];
        const draw_command &middle = rig.out.commands[1];
        const draw_command &after = rig.out.commands[2];
        CHECK(before.material == draw_material::SDF_TEXT);
        CHECK(before.indexCount == 12);
        CHECK(middle.material == draw_material::COVERAGE_TEXT);
        CHECK(middle.glyphs.from == glyph_page_ref::source::DYNAMIC_POOL);
        CHECK(middle.indexCount == 12);
        CHECK(after.material == draw_material::SDF_TEXT);
        CHECK(after.indexCount == 6);
        CHECK(after.effect == before.effect);
        CHECK(rig.pool.stats().glyphsRasterised >= 1);
        CHECK(rig.quads_of(draw_material::SOLID) == 0);
    }

    TEST_CASE("label - a glyph of a baked fallback names that font's pages, and a steady frame allocates nothing") {
        paint_rig rig = {};
        const text::font_family fallback =
          label_test_fallback(R"("render": {"mode": "SDF"}, "glyphs": {"sets": ["BASIC_LATIN", "CYRILLIC"]})");
        rig.fonts.family = text::testing::with_chain(rig.fonts.family, {fallback});
        static_cast<void>(rig.show(screen_json(label_test_node(2, "a\\u0416", 20.0f))));
        rig.frame();
        REQUIRE(rig.out.commands.size() == 2);
        CHECK(rig.out.commands[0].glyphs.from == glyph_page_ref::source::DYNAMIC_POOL);
        CHECK(rig.out.commands[1].material == draw_material::SDF_TEXT);
        CHECK(rig.out.commands[1].glyphs.from == glyph_page_ref::source::FONT_PAGE);
        CHECK(rig.out.commands[1].glyphs.font == LABEL_TEST_FALLBACK_ID);
        CHECK(rig.out.commands[1].glyphs.family == fallback.identity());
        rig.frame();
        CONJURE_CHECK_NO_ALLOCATIONS(rig.frame());
    }

    TEST_CASE("label - a line end starts a line below, at the label's left edge and as high as the text's lines are") {
        paint_rig rig = {};
        detail::element_tree &tree = rig.show(screen_json(label_test_node(2, "a\\nxa", 20.0f)));
        rig.frame();
        const std::vector<draw_command> commands = rig.commands_of(draw_material::COVERAGE_TEXT);
        REQUIRE(commands.size() == 1);
        REQUIRE(commands[0].indexCount == 3 * 6);
        const math::rect first = rig.quad_rect(commands[0].firstIndex);
        const math::rect below = rig.quad_rect(commands[0].firstIndex + 2 * 6);     // the 'a' of the second line
        const core::result<text::text_metrics> line =
          text::measure(rig.layouts, {.text = "x", .style = {.family = rig.fonts.family, .sizePx = 20.0f}});
        CONJURE_REQUIRE_OK(line);
        CHECK(below.min.x - first.min.x == doctest::Approx(line.value().size.x));
        CHECK(below.min.y - first.min.y == doctest::Approx(line.value().size.y));
        CHECK(tree.elements()[1].rect.height() == doctest::Approx(2.0f * line.value().size.y));
        CHECK(tree.elements()[1].rect.width() == doctest::Approx(2.0f * line.value().size.x));
    }

    TEST_CASE("label - a box 0 wide holds no glyph, and a FIT one holds them all") {
        paint_rig rig = {};
        const std::string none = R"({"id": 2, "type": "label", "name": "None", "text": "a0x", "size": 20,
          "layout": {"pivot": [0, 0], "x": {"anchor": 0, "position": 10, "size": {"mode": "FIXED", "value": 0}},
          "y": {"anchor": 0, "position": 10}}})";
        static_cast<void>(rig.show(screen_json(none)));
        rig.frame();
        CHECK(rig.quads_of(draw_material::COVERAGE_TEXT) == 0);

        paint_rig fit = {};
        static_cast<void>(fit.show(screen_json(label_test_node(2, "a0x", 20.0f))));
        fit.frame();
        CHECK(fit.quads_of(draw_material::COVERAGE_TEXT) == 3);
    }

    TEST_CASE("label - baked text needs no glyph pool, and a steady frame of it allocates nothing") {
        for (const std::string_view members : {LABEL_TEST_RASTER, LABEL_TEST_SDF}) {
            CAPTURE(members);
            paint_rig rig = {};
            label_test_family(rig, members);
            const conjure::testing::log_capture logs = {};
            const std::string nodes =
              label_test_node(2, "a0x", 20.0f) + ", " + label_test_node(3, "a0x", 15.0f, 200.0f);
            static_cast<void>(rig.show(screen_json(nodes)));
            rig.frame();
            rig.frame();
            CONJURE_CHECK_NO_ALLOCATIONS(rig.frame());
            const usize drawn = rig.out.vertices.size();
            CHECK(drawn == 6 * 4);

            const detail::paint_frame frame = {.surface = rig.context.layout_surface(), .scale = rig.context.scale()};
            const detail::paint_services services = {.layouts = &rig.layouts, .fonts = &rig.fonts};
            rig.painter.paint(rig.presented, frame, services, rig.out, rig.router.hits());
            CHECK(rig.out.vertices.size() == drawn);
        }
    }
}
