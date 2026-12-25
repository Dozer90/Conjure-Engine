#include "conjure/testing/doctest.h"

#include "conjure/testing/log_capture.h"
#include "conjure/testing/truetype_builder.h"

#include "kit/text/bundled_font_support.h"

#include "editor/kit/text/code_ligatures.h"
#include "editor/kit/text/ligature_atlas.h"
#include "editor/kit/typography.h"

#include "conjure/editor/theme.h"
#include "conjure/editor/ui/imgui_frame_scope.h"
#include "conjure/text/opentype_font.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <format>
#include <string>
#include <vector>

// ligature_atlas.h (private): the alternates of the code ligatures as custom glyphs of ImGui 1.91.9b's atlas
// (docs/design/04b_editor_widget_kit.md 3.16.2): reserved before Build() with ImGui's own advance and offsets (a
// negative bearing included), rasterised after it, spacers as invisible glyphs, a rasterizer density above 1, the
// bounds that keep a hostile font's glyph boxes from making ImGui assert or the copy leave its rectangle, the GPU's
// texture limit, and predict_packing, which must foresee ImGui's build exactly, the texture it allocates included.

using namespace conjure;
using namespace conjure::editor::kit::text;
using conjure::text::opentype_font;
using testing::glyph_id;
using testing::ligature_glyph;

namespace {
    constexpr ImWchar MONO_RANGES[] = {0x0020, 0x00FF, 0};

    // A texture limit no atlas reaches: ImGui's own limits decide.
    constexpr u32 NO_LIMIT = static_cast<u32>(ATLAS_MAX_HEIGHT);

    /// <summary>
    /// A font in its own atlas at a size, with the alternates reserved and, when 'draw', the atlas built and the
    /// alternates drawn. 'textureWidth' above 0 is the atlas's TexDesiredWidth; 'maxTextureSize' the GPU's limit
    /// reserve() takes (by default the tallest texture ImGui packs into, so ImGui's own limits decide).
    /// </summary>
    struct baked_test_font {
        std::vector<std::byte> bytes = {};
        code_ligatures ligatures = {};
        ImFontAtlas atlas = {};
        ImFont *font = nullptr;
        ligature_glyphs glyphs = {};
        bool reserved = false;
        bool built = false;

        explicit baked_test_font(
          f32 size,
          f32 density = 1.0f,
          std::vector<std::byte> fontBytes = testing::make_ligature_font(),
          bool draw = true,
          int textureWidth = 0,
          u32 maxTextureSize = NO_LIMIT
        ) :
            bytes(std::move(fontBytes)) {
            core::result<opentype_font> parsed = opentype_font::parse(bytes);
            REQUIRE(parsed.has_value());
            ligatures = code_ligatures::build(std::move(parsed).value());
            REQUIRE(ligatures.active());
            ImFontConfig config = {};
            config.FontDataOwnedByAtlas = false;
            config.OversampleH = 1;
            config.OversampleV = 1;
            config.PixelSnapH = true;
            config.RasterizerDensity = density;
            font = atlas.AddFontFromMemoryTTF(bytes.data(), static_cast<int>(bytes.size()), size, &config, MONO_RANGES);
            REQUIRE(font != nullptr);
            atlas.TexDesiredWidth = textureWidth;
            reserved = glyphs.reserve(atlas, font, ligatures, size, density, maxTextureSize);
            if (!draw) {
                return;
            }
            built = atlas.Build();
            if (built) {
                glyphs.draw(atlas);
            }
        }
    };

    /// <summary>
    /// The custom rectangles of the atlas that hold an alternate.
    /// </summary>
    [[nodiscard]] u32 alternate_rectangles(const ImFontAtlas &atlas) {
        u32 count = 0;
        for (const ImFontAtlasCustomRect &rectangle : atlas.CustomRects) {
            if (rectangle.GlyphID >= FIRST_PRIVATE_CODEPOINT) {
                ++count;
            }
        }
        return count;
    }

    /// <summary>
    /// The test font whose 8 x 'generations' extra glyphs are boxes reached through chained single substitutions:
    /// that many alternates with ink.
    /// </summary>
    [[nodiscard]] std::vector<std::byte> font_with_inked_alternates(u16 generations) {
        testing::ligature_font_options options = {};
        options.gsub = testing::build_chained_generations_gsub(generations);
        options.extraGlyphs = static_cast<u16>(8 * generations);
        options.extraGlyphsInked = true;
        return testing::make_ligature_font(options);
    }

    /// <summary>
    /// The prediction over a built atlas is that build: the same texture width, rows and custom rectangle places.
    /// 'builtHeight' is the texture's height when it was built, which the typography may have doubled since.
    /// </summary>
    void check_foreseen(const atlas_packing &packing, const ImFontAtlas &atlas, int builtHeight) {
        CHECK(packing.known);
        CHECK(packing.placed);
        CHECK(packing.width == atlas.TexWidth);
        const bool rounded = (atlas.Flags & ImFontAtlasFlags_NoPowerOfTwoHeight) == 0;
        CHECK((rounded ? static_cast<int>(ImUpperPowerOfTwo(packing.height)) : packing.height + 1) == builtHeight);
        // The texture ImGui allocates, which the GPU's limit is checked against.
        CHECK(packing.textureHeight == builtHeight);
        CHECK(packing.fits(static_cast<u32>(std::max(atlas.TexWidth, atlas.TexHeight))));
        REQUIRE(packing.rectangles.size() == static_cast<usize>(atlas.CustomRects.Size));
        for (usize index = 0; index < packing.rectangles.size(); ++index) {
            CAPTURE(index);
            const ImFontAtlasCustomRect &rectangle = atlas.CustomRects[static_cast<int>(index)];
            const rectangle_place built{rectangle.X, rectangle.Y, rectangle.IsPacked()};
            CHECK(packing.rectangles[index] == built);
        }
    }

    // A builder that is not ImGui's stb_truetype one.
    bool never_build(ImFontAtlas *) {
        return false;
    }

    const ImFontBuilderIO OTHER_BUILDER = {&never_build};

    /// <summary>
    /// The coverage of the atlas's alpha pixels under a glyph's texture rectangle.
    /// </summary>
    [[nodiscard]] u32 ink_of(const ImFontAtlas &atlas, const ImFontGlyph &glyph) {
        const int left = static_cast<int>(std::lround(glyph.U0 * static_cast<f32>(atlas.TexWidth)));
        const int right = static_cast<int>(std::lround(glyph.U1 * static_cast<f32>(atlas.TexWidth)));
        const int top = static_cast<int>(std::lround(glyph.V0 * static_cast<f32>(atlas.TexHeight)));
        const int bottom = static_cast<int>(std::lround(glyph.V1 * static_cast<f32>(atlas.TexHeight)));
        u32 ink = 0;
        for (int y = top; y < bottom; ++y) {
            for (int x = left; x < right; ++x) {
                ink += atlas.TexPixelsAlpha8[y * atlas.TexWidth + x];
            }
        }
        return ink;
    }
}

TEST_SUITE("editor/kit/text/ligature_atlas") {
    TEST_CASE("ligature_glyphs - every alternate is baked under its private codepoint with the cell's advance") {
        baked_test_font baked(12.0f);
        REQUIRE(baked.reserved);
        REQUIRE(baked.built);
        CHECK(baked.glyphs.size() == baked.ligatures.alternates().size());
        const ImFontGlyph *plain = baked.font->FindGlyphNoFallback(static_cast<ImWchar>('-'));
        REQUIRE(plain != nullptr);
        // 600 units of 1000 at 12 pixels, snapped: the cell is 7 pixels.
        CHECK(plain->AdvanceX == doctest::Approx(7.0f));
        for (const alternate_glyph &alternate : baked.ligatures.alternates()) {
            CAPTURE(alternate.glyph);
            const ImFontGlyph *glyph = baked.font->FindGlyphNoFallback(static_cast<ImWchar>(alternate.codepoint));
            REQUIRE(glyph != nullptr);
            CHECK(glyph->AdvanceX == plain->AdvanceX);
        }
    }

    TEST_CASE("ligature_glyphs - a ligature glyph reaches into the previous cell with its negative bearing") {
        baked_test_font baked(20.0f);
        REQUIRE(baked.built);
        const ImFontGlyph *plain = baked.font->FindGlyphNoFallback(static_cast<ImWchar>('-'));
        const ImFontGlyph *ligature = baked.font->FindGlyphNoFallback(static_cast<ImWchar>(0xE001));
        REQUIRE(plain != nullptr);
        REQUIRE(ligature != nullptr);
        CHECK(ligature->Visible);
        // The outline runs from -500 to 500 units: from -10 to 10 pixels at 20, the same height as a plain box.
        CHECK(ligature->X0 == doctest::Approx(-10.0f));
        CHECK(ligature->X1 == doctest::Approx(10.0f));
        CHECK(ligature->X0 < 0.0f);
        CHECK(plain->X0 == doctest::Approx(2.0f));
        // Its rectangle holds ink: it was rasterised after the build.
        CHECK(ink_of(baked.atlas, *ligature) > 0);
        CHECK(ink_of(baked.atlas, *plain) > 0);
    }

    TEST_CASE("ligature_glyphs - a spacer is an invisible glyph that keeps the cell") {
        baked_test_font baked(12.0f);
        REQUIRE(baked.built);
        const ImFontGlyph *spacer = baked.font->FindGlyphNoFallback(static_cast<ImWchar>(0xE000));
        REQUIRE(spacer != nullptr);
        CHECK_FALSE(spacer->Visible);
        CHECK(spacer->AdvanceX == doctest::Approx(7.0f));
        CHECK(baked.font->GetCharAdvance(static_cast<ImWchar>(0xE000)) == doctest::Approx(7.0f));
    }

    TEST_CASE("ligature_glyphs - a shaped run measures like the plain one") {
        baked_test_font baked(13.0f);
        REQUIRE(baked.built);
        shape_scratch scratch = {};
        std::string cells = {};
        REQUIRE(baked.ligatures.shape("a == x -> 0 != a", cells, scratch));
        const ImVec2 plain = baked.font->CalcTextSizeA(baked.font->FontSize, FLT_MAX, 0.0f, "a == x -> 0 != a");
        const ImVec2 shaped = baked.font->CalcTextSizeA(baked.font->FontSize, FLT_MAX, 0.0f, cells.c_str());
        CHECK(shaped.x == plain.x);
        CHECK(shaped.y == plain.y);
    }

    TEST_CASE("ligature_glyphs - a density of 2 rasterises twice as fine and keeps the quads in font pixels") {
        baked_test_font single(20.0f, 1.0f);
        baked_test_font doubled(20.0f, 2.0f);
        REQUIRE(single.built);
        REQUIRE(doubled.built);
        const ImFontGlyph *coarse = single.font->FindGlyphNoFallback(static_cast<ImWchar>(0xE002));
        const ImFontGlyph *fine = doubled.font->FindGlyphNoFallback(static_cast<ImWchar>(0xE002));
        REQUIRE(coarse != nullptr);
        REQUIRE(fine != nullptr);
        CHECK(fine->X0 == doctest::Approx(coarse->X0));
        CHECK(fine->X1 == doctest::Approx(coarse->X1));
        CHECK(fine->Y0 == doctest::Approx(coarse->Y0));
        CHECK(fine->Y1 == doctest::Approx(coarse->Y1));
        CHECK(fine->AdvanceX == coarse->AdvanceX);
        // Twice the texels in each direction.
        const f32 coarseTexels = (coarse->U1 - coarse->U0) * static_cast<f32>(single.atlas.TexWidth);
        const f32 fineTexels = (fine->U1 - fine->U0) * static_cast<f32>(doubled.atlas.TexWidth);
        CHECK(fineTexels == doctest::Approx(coarseTexels * 2.0f));
        // The plain glyphs agree with the alternates.
        const ImFontGlyph *plain = doubled.font->FindGlyphNoFallback(static_cast<ImWchar>('='));
        REQUIRE(plain != nullptr);
        CHECK(plain->AdvanceX == fine->AdvanceX);
    }

    TEST_CASE("ligature_glyphs - nothing is reserved for inactive ligatures or without a font") {
        ImFontAtlas atlas = {};
        ligature_glyphs glyphs = {};
        const code_ligatures inactive = {};
        CHECK_FALSE(glyphs.reserve(atlas, nullptr, inactive, 12.0f, 1.0f, NO_LIMIT));
        CHECK(glyphs.size() == 0);
        ImFont *font = atlas.AddFontDefault();
        CHECK_FALSE(glyphs.reserve(atlas, font, inactive, 12.0f, 1.0f, NO_LIMIT));

        core::result<opentype_font> parsed = opentype_font::parse(testing::make_ligature_font());
        REQUIRE(parsed.has_value());
        const code_ligatures active = code_ligatures::build(std::move(parsed).value());
        CHECK_FALSE(glyphs.reserve(atlas, nullptr, active, 12.0f, 1.0f, NO_LIMIT));
        CHECK_FALSE(glyphs.reserve(atlas, font, active, 0.0f, 1.0f, NO_LIMIT));
        // Nor for an atlas another builder builds, whose packing predict_packing does not know; nothing is said.
        atlas.FontBuilderIO = &OTHER_BUILDER;
        CHECK_FALSE(glyphs.reserve(atlas, font, active, 12.0f, 1.0f, NO_LIMIT));
        CHECK(glyphs.refusal().empty());
        atlas.FontBuilderIO = nullptr;
        for (const ImFontAtlasCustomRect &rect : atlas.CustomRects) {
            CHECK(rect.GlyphID == 0);
        }
        // Drawing what was never reserved does nothing.
        REQUIRE(atlas.Build());
        glyphs.draw(atlas);
        CHECK(font->FindGlyphNoFallback(static_cast<ImWchar>(0xE000)) == nullptr);
    }

    TEST_CASE("ligature_glyphs - an alternate more than MAX_ALTERNATE_EMS on a side turns its font's alternates off") {
        // The "==" glyph's box reaches 30000 units up, 29.9 em: no ligature is that tall, at 12 pixels (359 pixels)
        // as at 2200 (65780, past the 0xFFFF a custom rectangle holds). reserve() logs nothing itself.
        const u16 equalEqual = glyph_id(ligature_glyph::EQUAL_EQUAL_LIGA);
        std::vector<std::byte> bytes = testing::make_ligature_font();
        testing::set_glyph_box(bytes, equalEqual, -500, 100, 500, 30000);
        for (const f32 size : {12.0f, 2200.0f}) {
            CAPTURE(size);
            conjure::testing::log_capture logs = {};
            baked_test_font baked(size, 1.0f, bytes);
            CHECK_FALSE(baked.reserved);
            CHECK(baked.glyphs.size() == 0);
            CHECK(alternate_rectangles(baked.atlas) == 0);
            const std::string expected = std::format(
              "its alternate glyph {} is 1000 x 29900 units, more than the 4 em (4000 units) on a side the kit bakes",
              equalEqual
            );
            CHECK(baked.glyphs.refusal() == expected);
            CHECK(logs.count(core::log_level::WARN) == 0);
            // The font still builds, without alternates: its text draws plainly.
            CHECK(baked.built);
            CHECK(baked.font->FindGlyphNoFallback(static_cast<ImWchar>(0xE002)) == nullptr);
        }

        // Exactly MAX_ALTERNATE_EMS across or up is baked; one unit more is not.
        struct glyph_box {
            i32 left = 0;
            i32 bottom = 0;
            i32 right = 0;
            i32 top = 0;
            bool baked = false;
        };
        for (const glyph_box &box : {
          glyph_box{-500, 0, 500, 4000, true},
          glyph_box{-500, 0, 500, 4001, false},
          glyph_box{-2000, 0, 2000, 500, true},
          glyph_box{-2000, 0, 2001, 500, false},
        }) {
            CAPTURE(box.right - box.left);
            CAPTURE(box.top - box.bottom);
            std::vector<std::byte> sized = testing::make_ligature_font();
            testing::set_glyph_box(sized, equalEqual, box.left, box.bottom, box.right, box.top);
            baked_test_font baked(12.0f, 1.0f, sized, false);
            CHECK(baked.reserved == box.baked);
            CHECK(baked.glyphs.refusal().empty() == box.baked);
        }
    }

    TEST_CASE("ligature_glyphs - an alternate past MAX_ALTERNATE_PIXELS is refused where the texture could hold it") {
        // At 4200 pixels per em the ligatures' one-em boxes are 4200 x 2100 pixels: within MAX_ALTERNATE_EMS, and a
        // texture 8192 wide would place them, but no alternate that large is baked.
        std::vector<std::byte> bytes = testing::make_ligature_font();
        for (const ligature_glyph glyph : {
          ligature_glyph::HYPHEN_GREATER_LIGA,
          ligature_glyph::EQUAL_EQUAL_LIGA,
          ligature_glyph::EXCLAM_EQUAL_LIGA,
        }) {
            testing::set_glyph_box(bytes, glyph_id(glyph), -500, 0, 500, 500);
        }
        baked_test_font baked(4200.0f, 1.0f, bytes, false, 8192);
        CHECK_FALSE(baked.reserved);
        CHECK(alternate_rectangles(baked.atlas) == 0);
        CHECK(baked.glyphs.refusal().find("would be 4200 x 2100 pixels at this size, more than the 4096 the kit") !=
          std::string::npos);
        const std::array<rectangle_size, 3> boxes = {
          rectangle_size{4200, 2100},
          rectangle_size{4200, 2100},
          rectangle_size{4200, 2100},
        };
        const atlas_packing packing = predict_packing(baked.atlas, boxes);
        CHECK(packing.known);
        CHECK(packing.placed);
        CHECK(packing.width == 8192);
    }

    TEST_CASE("ligature_glyphs - alternates the texture ImGui chooses would not hold turn that font's alternates off") {
        // 6400 alternates, each a box 400 x 600 units: 120 x 180 pixels at 300 (121 x 181 with ImGui's padding), so 33
        // to a row of the widest texture ImGui chooses (4096) and 194 rows of 181, more than the 32768 it packs into
        // (it would assert).
        const std::vector<std::byte> bytes = font_with_inked_alternates(800);
        {
            conjure::testing::log_capture logs = {};
            baked_test_font baked(300.0f, 1.0f, bytes);
            CHECK_FALSE(baked.reserved);
            CHECK(alternate_rectangles(baked.atlas) == 0);
            CHECK(baked.glyphs.refusal() == "its 6400 alternate glyphs would not fit the font texture at this size");
            CHECK(logs.count(core::log_level::WARN) == 0);
            CHECK(baked.built);
        }

        // At 100 pixels they are 41 x 61 padded: for that surface ImGui chooses a texture 4096 wide, which holds them
        // in 65 rows, so they are baked; a texture 448 wide (TexDesiredWidth) holds 10 to a row and would need 640.
        {
            baked_test_font wide(100.0f, 1.0f, bytes);
            CHECK(wide.reserved);
            REQUIRE(wide.built);
            CHECK(wide.atlas.TexWidth == 4096);
            CHECK(alternate_rectangles(wide.atlas) == 6400);
            for (const ImFontAtlasCustomRect &rectangle : wide.atlas.CustomRects) {
                CHECK(rectangle.IsPacked());
            }
            baked_test_font narrow(100.0f, 1.0f, bytes, true, 448);
            CHECK_FALSE(narrow.reserved);
            CHECK_FALSE(narrow.glyphs.refusal().empty());
            CHECK(alternate_rectangles(narrow.atlas) == 0);
            CHECK(narrow.built);
            CHECK(narrow.atlas.TexWidth == 448);
            // 512 holds 12 to a row, 534 rows: they fit, and are baked.
            baked_test_font snug(100.0f, 1.0f, bytes, true, 512);
            CHECK(snug.reserved);
            REQUIRE(snug.built);
            CHECK(alternate_rectangles(snug.atlas) == 6400);
            CHECK(snug.atlas.TexHeight == 32768);
        }

        // At 8 pixels the same alternates fit a texture 512 wide, and every one is placed and drawn.
        conjure::testing::log_capture logs = {};
        baked_test_font compact(8.0f, 1.0f, bytes);
        CHECK(compact.reserved);
        REQUIRE(compact.built);
        CHECK(logs.count(core::log_level::WARN) == 0);
        CHECK(alternate_rectangles(compact.atlas) == 6400);
        for (const ImFontAtlasCustomRect &rectangle : compact.atlas.CustomRects) {
            CHECK(rectangle.IsPacked());
        }
        const ImWchar lastCodepoint = static_cast<ImWchar>(FIRST_PRIVATE_CODEPOINT + 6399);
        const ImFontGlyph *last = compact.font->FindGlyphNoFallback(lastCodepoint);
        REQUIRE(last != nullptr);
        CHECK(last->Visible);
        CHECK(ink_of(compact.atlas, *last) > 0);
    }

    TEST_CASE("ligature_glyphs - alternates past the GPU's texture limit are refused, naming the texture they need") {
        // At 8 pixels the 6400 alternates fit a texture 256 wide (TexDesiredWidth) a few times taller; a GPU that
        // takes a smaller one keeps the font without them, its text drawn plainly. reserve() logs nothing itself.
        constexpr int WIDTH = 256;
        const std::vector<std::byte> bytes = font_with_inked_alternates(800);
        baked_test_font unlimited(8.0f, 1.0f, bytes, true, WIDTH);
        REQUIRE(unlimited.reserved);
        REQUIRE(unlimited.built);
        const i32 width = unlimited.atlas.TexWidth;
        const i32 height = unlimited.atlas.TexHeight;
        REQUIRE(width == WIDTH);
        REQUIRE(height >= 4 * width);

        // Exactly the texture ImGui allocates is taken.
        baked_test_font exact(8.0f, 1.0f, bytes, true, WIDTH, static_cast<u32>(height));
        CHECK(exact.reserved);
        REQUIRE(exact.built);
        CHECK(exact.atlas.TexHeight == height);
        CHECK(alternate_rectangles(exact.atlas) == 6400);

        // Half as tall is not: the refusal names the texture they would make and the limit.
        conjure::testing::log_capture logs = {};
        const u32 half = static_cast<u32>(height / 2);
        baked_test_font halved(8.0f, 1.0f, bytes, true, WIDTH, half);
        CHECK_FALSE(halved.reserved);
        CHECK(alternate_rectangles(halved.atlas) == 0);
        const std::string expected = std::format(
          "its 6400 alternate glyphs would make the font texture {} x {}, past the GPU's limit of {} a side",
          width,
          height,
          half
        );
        CHECK(halved.glyphs.refusal() == expected);
        CHECK(logs.count(core::log_level::WARN) == 0);
        REQUIRE(halved.built);
        CHECK(static_cast<u32>(halved.atlas.TexHeight) <= half);
        CHECK(halved.font->FindGlyphNoFallback(static_cast<ImWchar>(FIRST_PRIVATE_CODEPOINT)) == nullptr);

        // A GPU that takes less than the texture's width refuses it too, however short.
        baked_test_font narrow(8.0f, 1.0f, bytes, false, WIDTH, static_cast<u32>(width - 1));
        CHECK_FALSE(narrow.reserved);
        CHECK(narrow.glyphs.refusal().find(std::format("past the GPU's limit of {} a side", width - 1)) !=
          std::string::npos);
    }

    TEST_CASE("predict_packing - foresees the texture width, its rows and every custom rectangle's place") {
        // Fonts with their alternates, built: the prediction over the built atlas is that build, rounded rows and,
        // rebuilt without the rounding, exact rows.
        const std::vector<std::byte> many = font_with_inked_alternates(800);
        struct setting {
            f32 size = 0.0f;
            bool many = false;
        };
        for (const setting &entry : {
          setting{12.0f, false},
          setting{40.0f, false},
          setting{8.0f, true},
          setting{100.0f, true},
        }) {
            CAPTURE(entry.size);
            CAPTURE(entry.many);
            baked_test_font baked(entry.size, 1.0f, entry.many ? many : testing::make_ligature_font());
            REQUIRE(baked.reserved);
            REQUIRE(baked.built);
            check_foreseen(predict_packing(baked.atlas, {}), baked.atlas, baked.atlas.TexHeight);
            baked.atlas.Flags |= ImFontAtlasFlags_NoPowerOfTwoHeight;
            REQUIRE(baked.atlas.Build());
            check_foreseen(predict_packing(baked.atlas, {}), baked.atlas, baked.atlas.TexHeight);
        }

        // Extra rectangles foreseen before they are added land where the build puts them.
        ImFontAtlas atlas = {};
        (void) atlas.AddFontDefault();
        const std::array<rectangle_size, 4> extra = {
          rectangle_size{30, 40},
          rectangle_size{200, 10},
          rectangle_size{7, 7},
          rectangle_size{500, 300},
        };
        const atlas_packing foreseen = predict_packing(atlas, extra);
        REQUIRE(foreseen.rectangles.size() == static_cast<usize>(atlas.CustomRects.Size) + extra.size());
        for (const rectangle_size &size : extra) {
            (void) atlas.AddCustomRectRegular(size.width, size.height);
        }
        REQUIRE(atlas.Build());
        check_foreseen(foreseen, atlas, atlas.TexHeight);
    }

    TEST_CASE("predict_packing - foresees the build of the bundled fonts up to the largest scale and density") {
        const std::filesystem::path folder = editor_test::bundled_font_folder();
        const std::array<std::filesystem::path, 1> folders = {folder};
        conjure::editor::ui::imgui_frame_scope scope{};
        conjure::editor::kit::typography type = {};
        ImFontAtlas &atlas = *ImGui::GetIO().Fonts;
        atlas.Flags |= ImFontAtlasFlags_NoPowerOfTwoHeight;
        struct setting {
            f32 fontSize = 0.0f;
            f32 uiScale = 0.0f;
            f32 density = 0.0f;
        };
        for (const setting &entry : {
          setting{13.0f, 1.0f, 1.0f},
          setting{conjure::editor::MAX_FONT_SIZE, 3.0f, 2.0f},
          setting{conjure::editor::MAX_FONT_SIZE, 3.0f, conjure::editor::kit::MAX_RASTERIZER_DENSITY},
        }) {
            CAPTURE(entry.density);
            conjure::editor::theme value = *conjure::editor::find_builtin_theme("Midnight");
            value.fonts.size = entry.fontSize;
            // A texture as tall as ImGui packs into, so the alternates are in every atlas foreseen.
            CONJURE_REQUIRE_OK(type.try_rebuild(value, entry.uiScale, folders, entry.density, NO_LIMIT));
            REQUIRE(type.shapes(conjure::editor::kit::type_role::LOG));
            const int builtHeight = static_cast<int>(type.report().textureSize.y);
            CHECK(atlas.TexHeight % builtHeight == 0);
            check_foreseen(predict_packing(atlas, {}), atlas, builtHeight);
        }
    }

    TEST_CASE("predict_packing - glyphs the custom rectangles crowd out, or another builder, are not placed") {
        ImFontAtlas atlas = {};
        ImFontConfig config = {};
        config.SizePixels = 64.0f;
        (void) atlas.AddFontDefault(&config);
        atlas.TexDesiredWidth = 512;
        const atlas_packing alone = predict_packing(atlas, {});
        REQUIRE(alone.known);
        REQUIRE(alone.placed);
        CHECK(alone.width == 512);
        // ImGui's own rectangles are registered first, as Build() registers them.
        CHECK(atlas.PackIdMouseCursors >= 0);
        CHECK(atlas.PackIdLines >= 0);
        const int padding = atlas.TexGlyphPadding;
        int tallest = 0;
        for (const ImFontAtlasCustomRect &rectangle : atlas.CustomRects) {
            tallest = std::max(tallest, rectangle.Height + padding);
        }

        // A rectangle as wide as the texture, packed first, leaves the rows ImGui's own rectangles need and no more:
        // every custom rectangle lands, but the 64 px glyphs do not.
        const std::array<rectangle_size, 1> wall = {rectangle_size{512 - padding, 32768 - padding - tallest}};
        const atlas_packing crowded = predict_packing(atlas, wall);
        CHECK(crowded.known);
        for (const rectangle_place &place : crowded.rectangles) {
            CHECK(place.placed);
        }
        CHECK_FALSE(crowded.placed);
        // One row more and one of ImGui's rectangles does not land either (ImGui would assert).
        const std::array<rectangle_size, 1> taller = {rectangle_size{512 - padding, 32768 - padding - tallest + 1}};
        const atlas_packing over = predict_packing(atlas, taller);
        CHECK(std::any_of(over.rectangles.begin(), over.rectangles.end(), [](const rectangle_place &place) {
            return !place.placed;
        }));
        CHECK_FALSE(over.placed);

        // Another builder's packing is not foreseen.
        atlas.FontBuilderIO = &OTHER_BUILDER;
        const atlas_packing other = predict_packing(atlas, {});
        CHECK_FALSE(other.known);
        CHECK_FALSE(other.placed);
        atlas.FontBuilderIO = nullptr;
    }

    TEST_CASE("predict_packing - the texture is ImGui's: rows rounded up to a power of two, or one more row exactly") {
        // A wall as wide as the texture, packed first, puts everything else below it, so its height moves the rows
        // one for one: sized for exactly 1024 rows.
        ImFontAtlas atlas = {};
        (void) atlas.AddFontDefault();
        atlas.TexDesiredWidth = 512;
        const int padding = atlas.TexGlyphPadding;
        const std::array<rectangle_size, 1> probe = {rectangle_size{512 - padding, 100}};
        const atlas_packing probed = predict_packing(atlas, probe);
        REQUIRE(probed.placed);
        const std::array<rectangle_size, 1> wall = {rectangle_size{512 - padding, 100 + 1024 - probed.height}};
        const atlas_packing exact = predict_packing(atlas, wall);
        REQUIRE(exact.placed);
        CHECK(exact.height == 1024);
        CHECK(exact.width == 512);
        CHECK(exact.textureHeight == 1024);
        CHECK(exact.fits(1024));
        CHECK_FALSE(exact.fits(1023));
        CHECK_FALSE(exact.fits(511));

        // One row more without the rounding: a 1024 texture no longer holds it.
        atlas.Flags |= ImFontAtlasFlags_NoPowerOfTwoHeight;
        const atlas_packing unrounded = predict_packing(atlas, wall);
        CHECK(unrounded.height == 1024);
        CHECK(unrounded.textureHeight == 1025);
        CHECK_FALSE(unrounded.fits(1024));
        CHECK(unrounded.fits(1025));

        // The builds allocate exactly that, both ways.
        (void) atlas.AddCustomRectRegular(wall[0].width, wall[0].height);
        REQUIRE(atlas.Build());
        CHECK(atlas.TexHeight == 1025);
        atlas.Flags &= ~ImFontAtlasFlags_NoPowerOfTwoHeight;
        REQUIRE(atlas.Build());
        CHECK(atlas.TexHeight == 1024);

        // Nothing fits that is not foreseen or not placed.
        CHECK_FALSE(atlas_packing{}.fits(NO_LIMIT));
        atlas_packing crowded = exact;
        crowded.placed = false;
        CHECK_FALSE(crowded.fits(NO_LIMIT));
    }

    TEST_CASE("ligature_glyphs - draw writes only inside the rectangles ImGui placed") {
        baked_test_font baked(20.0f, 1.0f, testing::make_ligature_font(), false);
        REQUIRE(baked.reserved);
        // Rectangles smaller than the glyphs' boxes, as if the atlas held less than was asked for.
        for (ImFontAtlasCustomRect &rectangle : baked.atlas.CustomRects) {
            if (rectangle.GlyphID >= FIRST_PRIVATE_CODEPOINT) {
                rectangle.Width = 2;
                rectangle.Height = 2;
            }
        }
        REQUIRE(baked.atlas.Build());
        const ImFontAtlas &atlas = baked.atlas;
        const usize pixels = static_cast<usize>(atlas.TexWidth) * static_cast<usize>(atlas.TexHeight);
        const std::vector<unsigned char> before(atlas.TexPixelsAlpha8, atlas.TexPixelsAlpha8 + pixels);
        baked.glyphs.draw(baked.atlas);

        const auto inside_alternate = [&atlas](int x, int y) {
            for (const ImFontAtlasCustomRect &rectangle : atlas.CustomRects) {
                const bool alternate = rectangle.GlyphID >= FIRST_PRIVATE_CODEPOINT;
                const bool across = x >= rectangle.X && x < rectangle.X + rectangle.Width;
                const bool down = y >= rectangle.Y && y < rectangle.Y + rectangle.Height;
                if (alternate && across && down) {
                    return true;
                }
            }
            return false;
        };
        u32 outside = 0;
        u32 inked = 0;
        for (int y = 0; y < atlas.TexHeight; ++y) {
            for (int x = 0; x < atlas.TexWidth; ++x) {
                const usize pixel = static_cast<usize>(y) * static_cast<usize>(atlas.TexWidth) + static_cast<usize>(x);
                if (atlas.TexPixelsAlpha8[pixel] == before[pixel]) {
                    continue;
                }
                if (inside_alternate(x, y)) {
                    ++inked;
                } else {
                    ++outside;
                }
            }
        }
        CHECK(outside == 0);
        CHECK(inked > 0);
        const ImFontGlyph *ligature = baked.font->FindGlyphNoFallback(static_cast<ImWchar>(0xE001));
        REQUIRE(ligature != nullptr);
        CHECK(ligature->X1 - ligature->X0 == doctest::Approx(2.0f));
    }
}
