#include "conjure/testing/doctest.h"

#include "conjure/testing/allocation_scope.h"
#include "conjure/testing/log_capture.h"
#include "conjure/testing/temp_directory.h"
#include "conjure/testing/truetype_builder.h"

#include "kit/text/bundled_font_support.h"
#include "ui/font_test_support.h"

#include "editor/kit/text/font_loader.h"
#include "editor/kit/text/ligature_atlas.h"
#include "editor/kit/typography.h"

#include "conjure/core/log.h"
#include "conjure/editor/kit/tokens.h"
#include "conjure/editor/theme.h"
#include "conjure/editor/ui/imgui_frame_scope.h"
#include "conjure/text/opentype_font.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <array>
#include <cfloat>
#include <cmath>
#include <filesystem>
#include <format>
#include <limits>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// typography.h (private): the twelve type roles baked from the bundled fonts and from hand-built ones, their weights,
// sizes, scale and rebakes, the GPU's texture limit (the code ligatures, the raster density and the raster scale giving
// way in turn, the built-in font last), the code ligatures of the mono roles (shaping, the cache, the advance check,
// the user setting, the ellipsis) and the log text (docs/design/04b_editor_widget_kit.md 3.16.2, 3.16.10).

using namespace conjure;
using namespace conjure::editor;
using namespace conjure::editor::kit;
using conjure::editor::ui::imgui_frame_scope;

namespace {
    constexpr std::array<type_role, 3> MONO_ROLES = {type_role::MONO, type_role::MONO_SMALL, type_role::LOG};
    constexpr ImU32 INK = IM_COL32(10, 200, 30, 255);

    // At 300 %, the font size whose roles just fit a texture that those of MAX_FONT_SIZE do not since PAGE_TITLE and
    // GROUP_CAPTION (#492) are baked too: the texture limit's steps show one by one, as they did there with ten roles.
    constexpr f32 STEPWISE_FONT_SIZE = 23.0f;

    [[nodiscard]] theme midnight() {
        const theme *builtIn = find_builtin_theme("Midnight");
        REQUIRE(builtIn != nullptr);
        return *builtIn;
    }

    [[nodiscard]] std::string font_name(const ImFont *font) {
        REQUIRE(font != nullptr);
        REQUIRE(font->Sources != nullptr);
        return std::string(font->Sources->Name);
    }

    /// <summary>
    /// The box test font (font_test_support.h) as Inter in every weight.
    /// </summary>
    void write_inter(const std::filesystem::path &folder, bool allWeights = true) {
        editor_test::write_test_font(folder / "Inter-Regular.ttf");
        if (allWeights) {
            editor_test::write_test_font(folder / "Inter-Medium.ttf");
            editor_test::write_test_font(folder / "Inter-SemiBold.ttf");
        }
    }

    /// <summary>
    /// The ligature test font as Fira Code.
    /// </summary>
    void write_ligature_fira(
      const std::filesystem::path &folder,
      const testing::ligature_font_options &options = {}
    ) {
        editor_test::write_bytes(folder / "FiraCode-Regular.ttf", testing::make_ligature_font(options));
    }

    [[nodiscard]] f32 line_ratio_of(const std::filesystem::path &file) {
        const core::result<conjure::text::face_metrics> metrics =
          conjure::text::read_face_metrics(editor_test::read_file_bytes(file));
        REQUIRE(metrics.has_value());
        return metrics.value().line_ratio();
    }

    /// <summary>
    /// The text the atlas measures for a run, as ImGui sizes it.
    /// </summary>
    [[nodiscard]] f32 imgui_width(ImFont *font, std::string_view text) {
        return font->CalcTextSizeA(font->FontSize, FLT_MAX, 0.0f, text.data(), text.data() + text.size()).x;
    }

    /// <summary>
    /// The glyph quads drawn in INK into a draw list since 'first': their left edges and texture coordinates.
    /// </summary>
    struct drawn_quad {
        f32 left = 0.0f;
        f32 right = 0.0f;
        ImVec2 uv = {};
    };

    [[nodiscard]] std::vector<drawn_quad> quads_of(const ImDrawList &list, int first) {
        std::vector<drawn_quad> quads = {};
        for (int index = first; index + 3 < list.VtxBuffer.Size; index += 4) {
            const ImDrawVert &corner = list.VtxBuffer[index];
            if (corner.col != INK) {
                continue;
            }
            quads.push_back(drawn_quad{corner.pos.x, list.VtxBuffer[index + 1].pos.x, corner.uv});
        }
        return quads;
    }

    /// <summary>
    /// Draws a text in a role inside a window of its own and returns the quads.
    /// </summary>
    [[nodiscard]] std::vector<drawn_quad> draw_quads(
      imgui_frame_scope &scope,
      const typography &type,
      type_role role,
      std::string_view text,
      f32 clipWidth = 0.0f,
      text_cut ending = text_cut::CHARACTERS
    ) {
        // The foreground list clips to the whole display, so no window clip rectangle culls a glyph.
        scope.begin_frame();
        ImGui::Begin("typography probe");
        ImDrawList *list = ImGui::GetForegroundDrawList();
        const int first = list->VtxBuffer.Size;
        type.draw(list, role, math::vec2(40.0f, 60.0f), INK, text, clipWidth, ending);
        std::vector<drawn_quad> quads = quads_of(*list, first);
        ImGui::End();
        scope.end_frame();
        return quads;
    }

    // ImGui's atlas builder, failing the next sFailedBuilds builds: a build that fails without asserting.
    i32 sFailedBuilds = 0;

    bool failing_build(ImFontAtlas *atlas) {
        if (sFailedBuilds > 0) {
            --sFailedBuilds;
            return false;
        }
        return ImFontAtlasGetBuilderForStbTruetype()->FontBuilder_Build(atlas);
    }

    const ImFontBuilderIO FAILING_BUILDER = {&failing_build};

    // ImGui's atlas builder behind another entry point, so predict_packing does not know it; it counts its builds.
    i32 sCountedBuilds = 0;

    bool counting_build(ImFontAtlas *atlas) {
        ++sCountedBuilds;
        return ImFontAtlasGetBuilderForStbTruetype()->FontBuilder_Build(atlas);
    }

    const ImFontBuilderIO COUNTING_BUILDER = {&counting_build};

    /// <summary>
    /// The custom rectangles the build did not place (ImGui would have asserted).
    /// </summary>
    [[nodiscard]] usize unplaced_rectangles(const ImFontAtlas &atlas) {
        usize unplaced = 0;
        for (const ImFontAtlasCustomRect &rectangle : atlas.CustomRects) {
            unplaced += rectangle.IsPacked() ? 0u : 1u;
        }
        return unplaced;
    }

    /// <summary>
    /// The rows of the font texture the last build filled, before ImGui rounds them up to a power of two.
    /// </summary>
    [[nodiscard]] i32 used_rows() {
        return kit::text::predict_packing(*ImGui::GetIO().Fonts, {}).height;
    }

    /// <summary>
    /// The printable ASCII glyphs of every font that the build crowded out (no glyph, or no quad).
    /// </summary>
    [[nodiscard]] usize lost_glyphs(const ImFontAtlas &atlas) {
        usize lost = 0;
        for (ImFont *font : atlas.Fonts) {
            // The dock chrome's font bakes no visible glyph by design (its space alone).
            if (font == find_chrome_font(atlas)) {
                continue;
            }
            for (ImWchar character = '!'; character <= '~'; ++character) {
                const ImFontGlyph *glyph = font->FindGlyphNoFallback(character);
                lost += glyph == nullptr || !glyph->Visible ? 1 : 0;
            }
        }
        return lost;
    }

    /// <summary>
    /// What the layout reads of a role: its font's size, its line height, a sample's advance and its cell.
    /// </summary>
    struct role_layout {
        f32 fontSize = 0.0f;
        f32 lineHeight = 0.0f;
        f32 advance = 0.0f;
        f32 cell = 0.0f;
    };

    [[nodiscard]] std::array<role_layout, TYPE_ROLE_COUNT> layout_of(const typography &type) {
        std::array<role_layout, TYPE_ROLE_COUNT> layout = {};
        for (usize index = 0; index < TYPE_ROLE_COUNT; ++index) {
            const type_role role = static_cast<type_role>(index);
            const ImFont *font = type.font(role);
            REQUIRE(font != nullptr);
            layout[index].fontSize = font->FontSize;
            layout[index].lineHeight = type.line_height(role);
            layout[index].advance = type.measure(role, "Layout of 0123 -> x").x;
            layout[index].cell = type.cell_width(role);
        }
        return layout;
    }

    /// <summary>
    /// The layout does not depend on the raster: the same sizes, line heights and advances (to float precision).
    /// </summary>
    void check_layout(
      const std::array<role_layout, TYPE_ROLE_COUNT> &actual,
      const std::array<role_layout, TYPE_ROLE_COUNT> &expected
    ) {
        for (usize index = 0; index < TYPE_ROLE_COUNT; ++index) {
            CAPTURE(to_string(static_cast<type_role>(index)));
            CHECK(actual[index].fontSize == expected[index].fontSize);
            CHECK(actual[index].lineHeight == expected[index].lineHeight);
            CHECK(actual[index].advance == doctest::Approx(expected[index].advance));
            CHECK(actual[index].cell == doctest::Approx(expected[index].cell));
        }
    }
}

TEST_SUITE("editor/kit/typography") {
    /*-------------------------------------------------------------------*/
    // Baking

    TEST_CASE("typography - every role bakes from the bundled files with its face, weight, size and line height") {
        const std::filesystem::path folder = editor_test::bundled_font_folder();
        const std::array<std::filesystem::path, 1> folders = {folder};
        testing::log_capture log = {};
        imgui_frame_scope scope{};
        typography type = {};
        CONJURE_REQUIRE_OK(type.try_rebuild(midnight(), 1.0f, folders));
        CHECK(type.built());
        CHECK(type.scale() == doctest::Approx(1.0f));
        CHECK(type.builds() == 1);
        const typography_report &report = type.report();
        CHECK(report.fonts.ui == "Inter");
        CHECK(report.fonts.mono == "Fira Code");
        CHECK(report.uiFile == folder / "Inter-Regular.ttf");
        CHECK(report.monoFile == folder / "FiraCode-Regular.ttf");
        CHECK(report.monoTagged);
        CHECK_FALSE(report.fellBack);
        CHECK(report.missingWeights.empty());
        CHECK(report.ligatures == kit::text::ligature_state::ACTIVE);

        const f32 interRatio = line_ratio_of(folder / "Inter-Regular.ttf");
        const f32 firaRatio = line_ratio_of(folder / "FiraCode-Regular.ttf");
        for (usize index = 0; index < TYPE_ROLE_COUNT; ++index) {
            const type_role role = static_cast<type_role>(index);
            const type_spec spec = spec_of(role);
            CAPTURE(to_string(role));
            ImFont *font = type.font(role);
            REQUIRE(font != nullptr);
            const bool mono = spec.face == type_face::MONO;
            const std::string family = mono ? "Fira Code" : "Inter";
            const std::string expectedName =
              std::string(kit::text::ROLE_FONT_TAG) + " " + std::string(to_string(role)) + ": " + family;
            CHECK(font_name(font) == expectedName);
            std::string_view weight = "Regular";
            if (spec.weight == 500) {
                weight = "Medium";
            } else if (spec.weight == 600) {
                weight = "SemiBold";
            }
            const std::string_view stem = mono ? "FiraCode" : "Inter";
            CHECK(report.roleFiles[index] == editor_test::bundled_font_file(folder, stem, weight));
            CHECK(report.roleWeights[index] == spec.weight);
            // CSS pixels per em: ImGui's size is the em times the face's ascender-to-descender ratio, exactly.
            const f32 size = spec.size * (mono ? firaRatio : interRatio);
            CHECK(font->FontSize == doctest::Approx(size));
            CHECK(report.roleSizes[index] == doctest::Approx(size));
            const f32 lineHeight = spec.lineHeight > 0.0f ? spec.lineHeight : size;
            CHECK(type.line_height(role) == doctest::Approx(lineHeight));
            CHECK(font->Sources->PixelSnapH == mono);
            if (mono) {
                CHECK(font->Sources->OversampleH == 1);
            }
            // The baked characters, the ellipsis and the arrow included; nothing past them.
            CHECK(font->FindGlyphNoFallback(static_cast<ImWchar>(0x00E9)) != nullptr);
            CHECK(font->FindGlyphNoFallback(static_cast<ImWchar>(0x2026)) != nullptr);
            CHECK(font->FindGlyphNoFallback(static_cast<ImWchar>(0x2192)) != nullptr);
            CHECK(font->FindGlyphNoFallback(static_cast<ImWchar>(0x0100)) == nullptr);
            CHECK(type.shapes(role) == mono);
        }
        // The roles keep their mockup line heights.
        CHECK(type.line_height(type_role::CAPTION) == doctest::Approx(16.0f));
        CHECK(type.line_height(type_role::BADGE) == doctest::Approx(15.0f));
        CHECK(type.line_height(type_role::MONO_SMALL) == doctest::Approx(16.0f));
        CHECK(type.line_height(type_role::LOG) == doctest::Approx(19.0f));

        // The editor's UI and code fonts come first, for the panels the kit has not taken over yet, the dock
        // chrome's font last; no ProggyClean.
        const ImFontAtlas *atlas = ImGui::GetIO().Fonts;
        REQUIRE(atlas->Fonts.Size == 3 + static_cast<int>(TYPE_ROLE_COUNT));
        CHECK(font_name(atlas->Fonts[0]) == std::string(kit::text::UI_FONT_TAG) + ": Inter");
        CHECK(font_name(atlas->Fonts[1]) == std::string(kit::text::MONO_FONT_TAG) + ": Fira Code");
        CHECK(atlas->Fonts[0]->FontSize == doctest::Approx(13.0f));
        CHECK(find_chrome_font(*atlas) == atlas->Fonts.back());
        CHECK(type.report().chromeFont);
        for (const ImFont *font : atlas->Fonts) {
            CHECK(font_name(font).find("ProggyClean") == std::string::npos);
        }
        // No warning; one INFO for Fira Code's type 2 lookup, which the kit does not replay.
        CHECK(log.count(core::log_level::WARN) == 0);
        CHECK(log.count(core::log_level::INFO) == 1);
        CHECK(log.contains(core::log_level::INFO, "type 2"));
    }

    TEST_CASE("typography - every built-in theme bakes from the bundled files without a warning") {
        const std::filesystem::path folder = editor_test::bundled_font_folder();
        const std::array<std::filesystem::path, 1> folders = {folder};
        testing::log_capture log = {};
        imgui_frame_scope scope{};
        typography type = {};
        for (const theme &value : builtin_themes()) {
            CAPTURE(value.name);
            CONJURE_REQUIRE_OK(type.try_rebuild(value, 1.0f, folders));
            CHECK(type.report().fonts.ui == value.fonts.ui);
            CHECK(type.report().fonts.mono == value.fonts.mono);
            CHECK(type.report().ligatures == kit::text::ligature_state::ACTIVE);
            CHECK(type.built());
            for (const ImFont *font : ImGui::GetIO().Fonts->Fonts) {
                CHECK(font_name(font).find("ProggyClean") == std::string::npos);
            }
        }
        CHECK(log.count(core::log_level::WARN) == 0);
        // The fonts draw.
        scope.begin_frame();
        ImGui::Begin("Bundled fonts");
        type.draw(ImGui::GetWindowDrawList(), type_role::BODY, math::vec2(10.0f), INK, "Inter draws the interface");
        type.draw(ImGui::GetWindowDrawList(), type_role::LOG, math::vec2(10.0f, 40.0f), INK, "if (a != b) { x => y; }");
        ImGui::End();
        scope.end_frame();
        CHECK(log.count(core::log_level::WARN) == 0);
    }

    TEST_CASE("typography - JetBrains Mono as the code font bakes, shapes and keeps its columns") {
        const std::filesystem::path folder = editor_test::bundled_font_folder();
        const std::array<std::filesystem::path, 1> folders = {folder};
        testing::log_capture log = {};
        imgui_frame_scope scope{};
        typography type = {};
        theme chosen = midnight();
        chosen.fonts.mono = "JetBrains Mono";
        CONJURE_REQUIRE_OK(type.try_rebuild(chosen, 1.0f, folders));
        CHECK(type.report().fonts.mono == "JetBrains Mono");
        CHECK(type.report().roleFiles[static_cast<usize>(type_role::MONO)] == folder / "JetBrainsMono-Regular.ttf");
        // JetBrains Mono's calt fits the subset and keeps its cells, so it shapes too.
        CHECK(type.report().ligatures == kit::text::ligature_state::ACTIVE);
        CHECK(log.count(core::log_level::WARN) == 0);
        CHECK(type.shapes(type_role::MONO));
        const std::string cells(type.cells(type_role::MONO, "a != b"));
        CHECK(cells != "a != b");
        CHECK(imgui_width(type.font(type_role::MONO), cells) == type.measure(type_role::MONO, "a != b").x);
        CONJURE_REQUIRE_OK(type.try_rebuild(chosen, 1.25f, folders));
        CHECK(log.count(core::log_level::WARN) == 0);
        // Mono columns come from the font's own advance: 600 of 1000 units at 12 pixels, snapped.
        CHECK(type.cell_width(type_role::MONO) == doctest::Approx(std::round(0.6f * 12.0f * 1.25f)));
    }

    TEST_CASE("typography - without font files ImGui's built-in font serves every role, with one warning") {
        testing::log_capture log = {};
        testing::temp_directory directory = {};
        imgui_frame_scope scope{};
        typography type = {};
        theme value = midnight();
        value.fonts.size = 16.0f;
        const std::array<std::filesystem::path, 1> folders = {directory.path() / "fonts"};
        CONJURE_REQUIRE_OK(type.try_rebuild(value, 1.0f, folders));
        CHECK(type.report().fonts.ui.empty());
        CHECK(type.report().fonts.mono.empty());
        CHECK(type.report().uiFile.empty());
        CHECK_FALSE(type.report().monoTagged);
        CHECK(type.ligatures() == nullptr);
        CHECK(type.built());
        const ImFontAtlas *atlas = ImGui::GetIO().Fonts;
        CHECK(atlas->Fonts[0]->FontSize == doctest::Approx(16.0f));
        CHECK(font_name(atlas->Fonts[0]).find("ProggyClean") != std::string::npos);
        // The roles are ImGui's font at their em size at this theme's scale (16 / 13).
        CHECK(type.font(type_role::BODY)->FontSize == doctest::Approx(std::trunc(12.0f * 16.0f / 13.0f)));
        CHECK(type.report().roleFiles[static_cast<usize>(type_role::BODY)].empty());
        // resolve_theme_fonts names both replacements in one warning.
        CHECK(log.count(core::log_level::WARN) == 1);
        CHECK(log.contains(core::log_level::WARN, "Inter"));
    }

    TEST_CASE("typography - a missing weight falls back to Regular with one warning") {
        testing::log_capture log = {};
        testing::temp_directory directory = {};
        const std::filesystem::path fonts = directory.path() / "fonts";
        write_inter(fonts, false);
        write_ligature_fira(fonts);
        imgui_frame_scope scope{};
        typography type = {};
        const std::array<std::filesystem::path, 1> folders = {fonts};
        CONJURE_REQUIRE_OK(type.try_rebuild(midnight(), 1.0f, folders));
        CHECK(type.report().missingWeights == std::vector<u16>{500, 600});
        for (const type_role role : {type_role::CONTROL, type_role::HEADING, type_role::AXIS}) {
            CAPTURE(to_string(role));
            CHECK(type.report().roleFiles[static_cast<usize>(role)] == fonts / "Inter-Regular.ttf");
            CHECK(type.report().roleWeights[static_cast<usize>(role)] == 400);
            CHECK(type.font(role) != nullptr);
        }
        CHECK(log.count(core::log_level::WARN) == 1);
        CHECK(log.contains(core::log_level::WARN, "Inter-Medium and Inter-SemiBold"));
        // The same fallback at the next rebake is not repeated.
        CONJURE_REQUIRE_OK(type.try_rebuild(midnight(), 1.5f, folders));
        CHECK(log.count(core::log_level::WARN) == 1);

        // A Medium file beside Regular is found; SemiBold still falls back.
        editor_test::write_test_font(fonts / "Inter-Medium.ttf");
        CONJURE_REQUIRE_OK(type.try_rebuild(midnight(), 1.0f, folders));
        CHECK(type.report().missingWeights == std::vector<u16>{600});
        CHECK(type.report().roleFiles[static_cast<usize>(type_role::CONTROL)] == fonts / "Inter-Medium.ttf");
        CHECK(type.report().roleWeights[static_cast<usize>(type_role::CONTROL)] == 500);
        CHECK(log.count(core::log_level::WARN) == 2);
    }

    TEST_CASE("typography - weights come from beside the family's chosen file, never from a later folder") {
        testing::log_capture log = {};
        testing::temp_directory directory = {};
        const std::filesystem::path user = directory.path() / "user";
        const std::filesystem::path bundled = directory.path() / "bundled";
        write_inter(user, false);
        write_inter(bundled, true);
        write_ligature_fira(bundled);
        imgui_frame_scope scope{};
        typography type = {};
        const std::array<std::filesystem::path, 2> folders = {user, bundled};
        CONJURE_REQUIRE_OK(type.try_rebuild(midnight(), 1.0f, folders));
        CHECK(type.report().uiFile == user / "Inter-Regular.ttf");
        CHECK(type.report().roleFiles[static_cast<usize>(type_role::CONTROL)] == user / "Inter-Regular.ttf");
        CHECK(type.report().missingWeights == std::vector<u16>{500, 600});
    }

    TEST_CASE("typography - the scale is fonts.size / 13 x uiScale, clamped, and every change rebakes") {
        testing::log_capture log = {};
        testing::temp_directory directory = {};
        const std::filesystem::path fonts = directory.path() / "fonts";
        write_inter(fonts);
        write_ligature_fira(fonts);
        imgui_frame_scope scope{};
        typography type = {};
        const std::array<std::filesystem::path, 1> folders = {fonts};
        CONJURE_REQUIRE_OK(type.try_rebuild(midnight(), 1.0f, folders));
        const f32 body = type.font(type_role::BODY)->FontSize;
        CHECK(body == doctest::Approx(12.0f));
        CHECK(type.cell_width(type_role::MONO) == doctest::Approx(7.0f));
        CHECK(type.line_height(type_role::LOG) == doctest::Approx(19.0f));

        CONJURE_REQUIRE_OK(type.try_rebuild(midnight(), 1.5f, folders));
        CHECK(type.builds() == 2);
        CHECK(type.scale() == doctest::Approx(1.5f));
        CHECK(type.font(type_role::BODY)->FontSize == doctest::Approx(18.0f));
        CHECK(type.font(type_role::LOG)->FontSize == doctest::Approx(11.5f * 1.5f));
        CHECK(type.line_height(type_role::LOG) == doctest::Approx(19.0f * 1.5f));
        CHECK(type.line_height(type_role::CAPTION) == doctest::Approx(24.0f));
        CHECK(type.cell_width(type_role::MONO) == doctest::Approx(std::round(0.6f * 18.0f)));

        theme larger = midnight();
        larger.fonts.size = 19.5f;
        CONJURE_REQUIRE_OK(type.try_rebuild(larger, 1.0f, folders));
        CHECK(type.scale() == doctest::Approx(1.5f));
        CHECK(type.font(type_role::TITLE)->FontSize == doctest::Approx(19.5f));
        CHECK(ImGui::GetIO().Fonts->Fonts[0]->FontSize == doctest::Approx(19.0f));

        CONJURE_REQUIRE_OK(type.try_rebuild(midnight(), 100.0f, folders));
        CHECK(type.scale() == doctest::Approx(MAX_KIT_SCALE));
        CONJURE_REQUIRE_OK(type.try_rebuild(midnight(), 0.01f, folders));
        CHECK(type.scale() == doctest::Approx(MIN_KIT_SCALE));
        CONJURE_REQUIRE_OK(type.try_rebuild(midnight(), -3.0f, folders));
        CHECK(type.scale() == doctest::Approx(1.0f));
        CHECK(log.count(core::log_level::WARN) == 0);
    }

    TEST_CASE("typography - bakes at the scale the tokens get, at the extremes of the settings too") {
        testing::log_capture log = {};
        testing::temp_directory directory = {};
        const std::filesystem::path fonts = directory.path() / "fonts";
        write_inter(fonts);
        write_ligature_fira(fonts);
        imgui_frame_scope scope{};
        typography type = {};
        const std::array<std::filesystem::path, 1> folders = {fonts};
        const f32 nan = std::numeric_limits<f32>::quiet_NaN();
        struct setting {
            f32 fontSize = 0.0f;
            f32 uiScale = 0.0f;
        };
        // The largest valid theme size at the largest uiScale (32 / 13 x 3 is 7.38), the smallest at the smallest,
        // a scale past both ends and values that are not positive numbers.
        for (const setting &entry : {
          setting{MAX_FONT_SIZE, 3.0f},
          setting{MIN_FONT_SIZE, 0.5f},
          setting{13.0f, 100.0f},
          setting{13.0f, 0.01f},
          setting{24.0f, 2.0f},
          setting{nan, 1.0f},
          setting{13.0f, nan},
        }) {
            CAPTURE(entry.fontSize);
            CAPTURE(entry.uiScale);
            theme value = midnight();
            value.fonts.size = entry.fontSize;
            CONJURE_REQUIRE_OK(type.try_rebuild(value, entry.uiScale, folders));
            CHECK(type.scale() == make_token_set(value, entry.uiScale).scale);
            CHECK(type.scale() == kit_scale(entry.fontSize, entry.uiScale));
            CHECK(type.report().scale == type.scale());
        }
        CHECK(log.count(core::log_level::WARN) == 0);
    }

    TEST_CASE("typography - a fonts.size that is not a positive number bakes at 13 px and scale 1") {
        testing::log_capture log = {};
        testing::temp_directory directory = {};
        const std::filesystem::path fonts = directory.path() / "fonts";
        write_inter(fonts);
        write_ligature_fira(fonts);
        imgui_frame_scope scope{};
        typography type = {};
        const std::array<std::filesystem::path, 1> folders = {fonts};
        const f32 infinity = std::numeric_limits<f32>::infinity();
        const f32 nan = std::numeric_limits<f32>::quiet_NaN();
        for (const f32 bad : {0.0f, -4.0f, infinity, nan}) {
            CAPTURE(bad);
            theme value = midnight();
            value.fonts.size = bad;
            CONJURE_REQUIRE_OK(type.try_rebuild(value, 1.0f, folders));
            CHECK(type.built());
            CHECK(type.scale() == 1.0f);
            CHECK(type.font(type_role::BODY)->FontSize == doctest::Approx(12.0f));
            // The editor's own UI and code fonts, for the panels not migrated yet, at the base size as well.
            CHECK(ImGui::GetIO().Fonts->Fonts[0]->FontSize == doctest::Approx(KIT_BASE_FONT_SIZE));
            CHECK(ImGui::GetIO().Fonts->Fonts[1]->FontSize == doctest::Approx(KIT_BASE_FONT_SIZE));
        }
        CHECK(log.count(core::log_level::WARN) == 0);
    }

    TEST_CASE("typography - a rasterizer density rasterises finer and keeps the layout") {
        testing::temp_directory directory = {};
        const std::filesystem::path fonts = directory.path() / "fonts";
        write_inter(fonts);
        write_ligature_fira(fonts);
        imgui_frame_scope scope{};
        typography type = {};
        const std::array<std::filesystem::path, 1> folders = {fonts};
        CONJURE_REQUIRE_OK(type.try_rebuild(midnight(), 1.0f, folders, 2.0f));
        CHECK(type.report().rasterizerDensity == doctest::Approx(2.0f));
        CHECK(type.font(type_role::MONO)->Sources->RasterizerDensity == doctest::Approx(2.0f));
        CHECK(type.font(type_role::MONO)->FontSize == doctest::Approx(12.0f));
        CHECK(type.measure(type_role::MONO, "a -> x").x == doctest::Approx(6.0f * 7.0f));
        CHECK(imgui_width(type.font(type_role::MONO), type.cells(type_role::MONO, "a -> x")) ==
          doctest::Approx(6.0f * 7.0f));
        CONJURE_REQUIRE_OK(type.try_rebuild(midnight(), 1.0f, folders, 40.0f));
        CHECK(type.report().rasterizerDensity == doctest::Approx(MAX_RASTERIZER_DENSITY));
    }

    TEST_CASE("typography - one file for both families leaves the code roles to the UI font, without ligatures") {
        testing::log_capture log = {};
        testing::temp_directory directory = {};
        const std::filesystem::path fonts = directory.path() / "fonts";
        write_ligature_fira(fonts);
        imgui_frame_scope scope{};
        typography type = {};
        const std::array<std::filesystem::path, 1> folders = {fonts};
        CONJURE_REQUIRE_OK(type.try_rebuild(midnight(), 1.0f, folders));
        CHECK(type.report().fonts.ui == "Fira Code");
        CHECK(type.report().fonts.mono == "Fira Code");
        CHECK_FALSE(type.report().monoTagged);
        CHECK(type.report().monoFile.empty());
        CHECK(type.ligatures() == nullptr);
        CHECK(type.report().roleFiles[static_cast<usize>(type_role::MONO)] == fonts / "FiraCode-Regular.ttf");
        CHECK_FALSE(type.shapes(type_role::MONO));
        CHECK(ImGui::GetIO().Fonts->Fonts.Size == 2 + static_cast<int>(TYPE_ROLE_COUNT));
    }

    TEST_CASE("typography - a damaged file is refused with a warning and the next file of its family serves") {
        testing::log_capture log = {};
        testing::temp_directory directory = {};
        const std::filesystem::path fonts = directory.path() / "fonts";
        std::vector<std::byte> damaged = editor_test::make_test_font();
        damaged.resize(damaged.size() / 2);
        editor_test::write_bytes(fonts / "Inter-Regular.ttf", damaged);
        editor_test::write_test_font(fonts / "Inter.ttf");
        editor_test::write_test_font(fonts / "Inter-Medium.ttf");
        editor_test::write_test_font(fonts / "Inter-SemiBold.ttf");
        write_ligature_fira(fonts);
        imgui_frame_scope scope{};
        typography type = {};
        const std::array<std::filesystem::path, 1> folders = {fonts};
        CONJURE_REQUIRE_OK(type.try_rebuild(midnight(), 1.0f, folders));
        CHECK(type.report().uiFile == fonts / "Inter.ttf");
        CHECK(type.report().roleFiles[static_cast<usize>(type_role::HEADING)] == fonts / "Inter-SemiBold.ttf");
        CHECK(log.count(core::log_level::WARN) == 1);
        CHECK(log.contains(core::log_level::WARN, "Inter-Regular.ttf"));
        CHECK(log.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("typography - an atlas that does not build falls back to the built-in font with one warning") {
        testing::log_capture log = {};
        testing::temp_directory directory = {};
        const std::filesystem::path fonts = directory.path() / "fonts";
        write_inter(fonts);
        write_ligature_fira(fonts);
        imgui_frame_scope scope{};
        ImFontAtlas *atlas = ImGui::GetIO().Fonts;
        atlas->FontBuilderIO = &FAILING_BUILDER;
        sFailedBuilds = 1;
        typography type = {};
        const std::array<std::filesystem::path, 1> folders = {fonts};
        const core::result<void> rebuilt = type.try_rebuild(midnight(), 1.0f, folders);
        atlas->FontBuilderIO = nullptr;
        CONJURE_REQUIRE_OK(rebuilt);
        CHECK(sFailedBuilds == 0);
        CHECK(type.report().fellBack);
        CHECK(type.report().fonts.ui.empty());
        CHECK(type.report().fonts.mono.empty());
        CHECK_FALSE(type.report().monoTagged);
        CHECK(type.ligatures() == nullptr);
        // The built-in font serves the roles, and the dock chrome keeps a font of its own, ImGui's built-in one.
        REQUIRE(atlas->Fonts.Size == 2);
        CHECK(atlas->IsBuilt());
        for (usize index = 0; index < TYPE_ROLE_COUNT; ++index) {
            CHECK(type.font(static_cast<type_role>(index)) == atlas->Fonts[0]);
        }
        CHECK(find_chrome_font(*atlas) == atlas->Fonts[1]);
        CHECK(type.report().chromeFont);
        CHECK(type.built());
        CHECK(log.count(core::log_level::WARN) == 1);
        CHECK(log.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("typography - try_rebuild needs a context and a closed frame, and rebuild then does nothing") {
        const theme value = midnight();
        const std::array<std::filesystem::path, 0> folders = {};
        typography type = {};
        REQUIRE(ImGui::GetCurrentContext() == nullptr);
        CONJURE_CHECK_ERROR(type.try_rebuild(value, 1.0f, folders), core::error_code::INVALID_STATE);
        type.rebuild(value, 1.0f, folders);
        CHECK(type.builds() == 0);
        CHECK(type.font(type_role::BODY) == nullptr);
        CHECK_FALSE(type.built());
        CHECK(type.measure(type_role::BODY, "text") == math::vec2(0.0f));
        CHECK(type.line_height(type_role::BODY) == 0.0f);
        CHECK(type.cell_width(type_role::MONO) == 0.0f);
        imgui_frame_scope scope{};
        scope.begin_frame();
        CONJURE_CHECK_ERROR(type.try_rebuild(value, 1.0f, folders), core::error_code::INVALID_STATE);
        scope.end_frame();
        testing::log_capture log = {};
        type.rebuild(value, 1.0f, folders);
        CHECK(type.builds() == 1);
    }

    TEST_CASE("typography - font() is nullptr once someone else rebuilds the atlas or another context is current") {
        testing::log_capture log = {};
        testing::temp_directory directory = {};
        const std::filesystem::path fonts = directory.path() / "fonts";
        write_inter(fonts);
        write_ligature_fira(fonts);
        imgui_frame_scope scope{};
        typography type = {};
        const std::array<std::filesystem::path, 1> folders = {fonts};
        CONJURE_REQUIRE_OK(type.try_rebuild(midnight(), 1.0f, folders));
        REQUIRE(type.built());

        ImGuiContext *own = ImGui::GetCurrentContext();
        ImGuiContext *other = ImGui::CreateContext();
        ImGui::SetCurrentContext(other);
        CHECK(type.font(type_role::BODY) == nullptr);
        CHECK_FALSE(type.built());
        ImGui::DestroyContext(other);
        ImGui::SetCurrentContext(own);
        CHECK(type.built());

        ImFontAtlas *atlas = ImGui::GetIO().Fonts;
        atlas->Clear();
        (void) atlas->AddFontDefault();
        REQUIRE(atlas->Build());
        CHECK(type.font(type_role::BODY) == nullptr);
        CHECK_FALSE(type.built());
        CHECK(type.measure(type_role::MONO, "abc") == math::vec2(0.0f));

        CONJURE_REQUIRE_OK(type.try_rebuild(midnight(), 1.0f, folders));
        CHECK(type.built());
        // Another typography baking the same fonts into the atlas takes it over, whatever addresses its fonts get.
        typography rival = {};
        CONJURE_REQUIRE_OK(rival.try_rebuild(midnight(), 1.0f, folders));
        CHECK(rival.built());
        CHECK_FALSE(type.built());
        CHECK(type.font(type_role::LOG) == nullptr);
        CONJURE_REQUIRE_OK(type.try_rebuild(midnight(), 1.0f, folders));
        CHECK(type.built());
        CHECK_FALSE(rival.built());
        type.release();
        CHECK_FALSE(type.built());
        CHECK(type.ligatures() == nullptr);
        CHECK(type.line_height(type_role::BODY) == 0.0f);
    }

    /*-------------------------------------------------------------------*/
    // Measuring

    TEST_CASE("typography - measure gives the advance and the line height, fitting_length whole characters") {
        testing::temp_directory directory = {};
        const std::filesystem::path fonts = directory.path() / "fonts";
        write_inter(fonts);
        write_ligature_fira(fonts);
        imgui_frame_scope scope{};
        typography type = {};
        const std::array<std::filesystem::path, 1> folders = {fonts};
        CONJURE_REQUIRE_OK(type.try_rebuild(midnight(), 1.0f, folders));
        CHECK(type.measure(type_role::MONO, "") == math::vec2(0.0f, type.line_height(type_role::MONO)));
        CHECK(type.measure(type_role::LOG, "a0x").x == doctest::Approx(3.0f * type.cell_width(type_role::LOG)));
        CHECK(type.measure(type_role::LOG, "a0x").y == doctest::Approx(19.0f));
        CHECK(type.measure(type_role::LOG, "a\nx").y == doctest::Approx(38.0f));
        CHECK(type.fitting_length(type_role::MONO, "a0x!", 14.0f) == 2);
        CHECK(type.fitting_length(type_role::MONO, "a0x!", 13.9f) == 1);
        CHECK(type.fitting_length(type_role::MONO, "a0x!", 100.0f) == 4);
        CHECK(type.fitting_length(type_role::MONO, "a0\nx", 100.0f) == 2);
        CHECK(type.fitting_length(type_role::MONO, "", 100.0f) == 0);
        // Characters outside the baked ranges advance as ImGui's fallback glyph does, in whole characters.
        CHECK(type.fitting_length(type_role::MONO, "\xE2\x82\xAC" "a", 100.0f) == 4);
    }

    /*-------------------------------------------------------------------*/
    // Ligatures

    TEST_CASE("typography - the mono roles shape the test font's ligatures and keep every cell") {
        testing::log_capture log = {};
        testing::temp_directory directory = {};
        const std::filesystem::path fonts = directory.path() / "fonts";
        write_inter(fonts);
        write_ligature_fira(fonts);
        imgui_frame_scope scope{};
        typography type = {};
        const std::array<std::filesystem::path, 1> folders = {fonts};
        CONJURE_REQUIRE_OK(type.try_rebuild(midnight(), 1.0f, folders));
        REQUIRE(type.report().ligatures == kit::text::ligature_state::ACTIVE);
        CHECK(log.count(core::log_level::WARN) == 0);
        for (const type_role role : MONO_ROLES) {
            CAPTURE(to_string(role));
            CHECK(type.shapes(role));
            const std::string_view cells = type.cells(role, "a -> x");
            CHECK(cells == "a \xEE\x80\x80\xEE\x80\x81 x");
            // measure() never shapes, and the shaped cells measure the same through ImGui.
            CHECK(type.measure(role, "a -> x").x == imgui_width(type.font(role), "a -> x"));
            CHECK(imgui_width(type.font(role), type.cells(role, "a -> x")) == type.measure(role, "a -> x").x);
        }
        CHECK_FALSE(type.shapes(type_role::BODY));
        CHECK(type.cells(type_role::BODY, "a -> x") == "a -> x");

        // Drawn: the last cell lands where the plain run puts it; the spacer draws no quad and the ligature glyph
        // reaches back one cell.
        const std::vector<drawn_quad> shaped = draw_quads(scope, type, type_role::MONO, "a->x");
        type.set_code_ligatures(false);
        const std::vector<drawn_quad> plain = draw_quads(scope, type, type_role::MONO, "a->x");
        type.set_code_ligatures(true);
        REQUIRE(shaped.size() == 3);
        REQUIRE(plain.size() == 4);
        CHECK(shaped.front().left == plain.front().left);
        CHECK(shaped.back().left == plain.back().left);
        const f32 cell = type.cell_width(type_role::MONO);
        CHECK(shaped[1].left < plain[2].left);
        CHECK(shaped[1].left == doctest::Approx(plain[2].left - cell).epsilon(0.2));
        CHECK((shaped[1].uv.x != plain[2].uv.x || shaped[1].uv.y != plain[2].uv.y));
    }

    TEST_CASE("typography - the bundled Fira Code shapes every sample and measures it as the plain text") {
        const std::filesystem::path folder = editor_test::bundled_font_folder();
        const std::array<std::filesystem::path, 1> folders = {folder};
        testing::log_capture log = {};
        imgui_frame_scope scope{};
        typography type = {};
        CONJURE_REQUIRE_OK(type.try_rebuild(midnight(), 1.0f, folders));
        for (const type_role role : MONO_ROLES) {
            for (const std::string_view sample : {"==", "===", "!=", "!==", "->", "<=>", "=>", "--", "-->", "0xFF"}) {
                CAPTURE(to_string(role));
                CAPTURE(sample);
                const std::string cells(type.cells(role, sample));
                CHECK(cells != sample);
                const f32 width = type.measure(role, sample).x;
                CHECK(width == imgui_width(type.font(role), sample));
                CHECK(imgui_width(type.font(role), cells) == width);
            }
        }
        // A whole code line, too.
        const std::string_view line = "if (a != b && c == d) { e => f; g -> h; } // 0xFF <=> x";
        CHECK(imgui_width(type.font(type_role::LOG), type.cells(type_role::LOG, line)) ==
          type.measure(type_role::LOG, line).x);
        // Mono columns are the font's own advance: 1200 of 1950 units, snapped.
        CHECK(type.cell_width(type_role::MONO) == doctest::Approx(std::round(1200.0f / 1950.0f * 12.0f)));
        CHECK(type.cell_width(type_role::LOG) == doctest::Approx(std::round(1200.0f / 1950.0f * 11.5f)));
    }

    TEST_CASE("typography - the bundled Fira Code keeps its ligatures in the mono roles up to the 16384 texture") {
        // The largest theme size at the largest uiScale (kit scale 6) at every rasterizer density whose atlas a 16384
        // texture holds with every alternate (density 3: 4096 x 16384), and a Retina display at fonts.size 24 and
        // 300 %: the alternates (Fira Code's widest is 2.31 em, 499 pixels at density 3) are all baked, and every glyph
        // of every font still lands in the texture. Density 4 is the next case's.
        const std::filesystem::path folder = editor_test::bundled_font_folder();
        const std::array<std::filesystem::path, 1> folders = {folder};
        testing::log_capture log = {};
        imgui_frame_scope scope{};
        typography type = {};
        struct setting {
            f32 fontSize = 0.0f;
            f32 uiScale = 0.0f;
            f32 density = 0.0f;
        };
        for (const setting &entry : {
          setting{24.0f, 3.0f, 2.0f},
          setting{MAX_FONT_SIZE, 3.0f, 1.0f},
          setting{MAX_FONT_SIZE, 3.0f, 2.0f},
          setting{MAX_FONT_SIZE, 3.0f, 3.0f},
        }) {
            CAPTURE(entry.fontSize);
            CAPTURE(entry.density);
            theme value = midnight();
            value.fonts.size = entry.fontSize;
            CONJURE_REQUIRE_OK(type.try_rebuild(value, entry.uiScale, folders, entry.density));
            CHECK(type.scale() == kit_scale(entry.fontSize, entry.uiScale));
            CHECK(type.report().rasterizerDensity == entry.density);
            CHECK(type.report().textureSize.y <= DEFAULT_MAX_TEXTURE_SIZE);
            REQUIRE(type.ligatures() != nullptr);
            const std::span<const kit::text::alternate_glyph> alternates = type.ligatures()->alternates();
            REQUIRE_FALSE(alternates.empty());
            for (const type_role role : MONO_ROLES) {
                CAPTURE(to_string(role));
                CHECK(type.shapes(role));
                CHECK(type.cells(role, "a -> b != c") != "a -> b != c");
                ImFont *font = type.font(role);
                REQUIRE(font != nullptr);
                const usize baked = static_cast<usize>(std::count_if(
                  alternates.begin(),
                  alternates.end(),
                  [font](const kit::text::alternate_glyph &alternate) {
                      return font->FindGlyphNoFallback(static_cast<ImWchar>(alternate.codepoint)) != nullptr;
                  }
                ));
                CHECK(baked == alternates.size());
            }
            const ImFontAtlas &atlas = *ImGui::GetIO().Fonts;
            CHECK(unplaced_rectangles(atlas) == 0);
            CHECK(lost_glyphs(atlas) == 0);
        }
        CHECK(log.count(core::log_level::WARN) == 0);
    }

    /*-------------------------------------------------------------------*/
    // The GPU's texture limit

    TEST_CASE("typography - the twelve roles fill no more rows of the font texture than were measured") {
        // Measured on 2026-12-29 with the bundled fonts and every alternate, PAGE_TITLE and GROUP_CAPTION included,
        // the titles and group names of the approved settings windows (#492); the ten roles before them are beside it.
        // The texture's height is a power of two and would hide a growth for long. So the rows may grow by 3.9 %, what
        // the ten roles had left where they were tightest: 3943 of 4096 rows at density 2 with MONO's alternates. The
        // smallest role takes more than that. A change that needs more rows says here what they are for.
        constexpr f32 GROWTH = 4096.0f / 3943.0f;
        struct setting {
            f32 fontSize = 0.0f;
            f32 uiScale = 0.0f;
            f32 density = 0.0f;
            math::uvec2 texture = {};
            i32 rows = 0;
        };
        const std::filesystem::path folder = editor_test::bundled_font_folder();
        const std::array<std::filesystem::path, 1> folders = {folder};
        testing::log_capture log = {};
        imgui_frame_scope scope{};
        for (const setting &entry : {
          setting{13.0f, 1.0f, 1.0f, math::uvec2(512, 1024), 830},                          // ten roles: 684
          setting{13.0f, 1.5f, 1.0f, math::uvec2(1024, 1024), 757},                         // 617
          setting{13.0f, 2.0f, 1.0f, math::uvec2(1024, 2048), 1148},                        // 989, in 1024 x 1024
          setting{13.0f, 3.0f, 1.0f, math::uvec2(1024, 2048), 1641},                        // 1391
          setting{MAX_FONT_SIZE, 3.0f, 1.0f, math::uvec2(2048, 4096), 3070},                // 2599
          setting{MAX_FONT_SIZE, 3.0f, 2.0f, math::uvec2(4096, 8192), 5771},                // 4832
          setting{MAX_FONT_SIZE, 3.0f, MAX_RASTERIZER_DENSITY, math::uvec2(4096, 32768), 23002},    // 19301
        }) {
            CAPTURE(entry.fontSize);
            CAPTURE(entry.uiScale);
            CAPTURE(entry.density);
            typography type = {};
            theme value = midnight();
            value.fonts.size = entry.fontSize;
            CONJURE_REQUIRE_OK(type.try_rebuild(value, entry.uiScale, folders, entry.density, 32768));
            CHECK(type.report().rasterizerDensity == entry.density);
            CHECK(type.shapes(type_role::LOG));
            CHECK(type.report().textureSize == entry.texture);
            CHECK(static_cast<f32>(used_rows()) <= static_cast<f32>(entry.rows) * GROWTH);
        }
        CHECK(log.count(core::log_level::WARN) == 0);
    }

    TEST_CASE("typography - at density 4 the largest type passes a 16384 texture and lands on density 3") {
        // Kit scale 6: without any alternate the roles fill 17034 rows, 650 more than the GPU takes, so the density
        // gives way after the alternates. At 3 they fill 9613; the alternates are not tried again.
        const std::filesystem::path folder = editor_test::bundled_font_folder();
        const std::array<std::filesystem::path, 1> folders = {folder};
        testing::log_capture log = {};
        imgui_frame_scope scope{};
        typography type = {};
        theme value = midnight();
        value.fonts.size = MAX_FONT_SIZE;
        CONJURE_REQUIRE_OK(type.try_rebuild(value, 3.0f, folders, MAX_RASTERIZER_DENSITY));
        const typography_report &report = type.report();
        CHECK(report.scale == MAX_KIT_SCALE);
        CHECK(report.maxTextureSize == DEFAULT_MAX_TEXTURE_SIZE);
        CHECK(report.requestedDensity == MAX_RASTERIZER_DENSITY);
        CHECK(report.rasterizerDensity == 3.0f);
        CHECK_FALSE(report.fellBack);
        CHECK(report.textureSize == math::uvec2(4096, 16384));
        for (const type_role role : MONO_ROLES) {
            CAPTURE(to_string(role));
            CHECK_FALSE(type.shapes(role));
        }
        CHECK(lost_glyphs(*ImGui::GetIO().Fonts) == 0);
        CHECK(log.count(core::log_level::WARN) == 2);
        CHECK(log.contains(core::log_level::WARN, "no code ligatures in the mono, mono_small and log text"));
        CHECK(log.contains(
          core::log_level::WARN,
          "the type roles need a font texture of 4096 x 32768 at rasterizer density 4, past the GPU's limit of 16384 a "
          "side; they are rasterised at density 3 instead"
        ));
    }

    TEST_CASE("typography - at kit scale 5.3 and density 4 the alternates past a 16384 texture give way, one warning") {
        // Every alternate at density 4 needs 4096 x 32768 (17955 rows), which D3D12 and many Vulkan GPUs refuse (the
        // editor would then show no text). MONO's are reserved first and fit (15003 rows); MONO_SMALL's and LOG's
        // beside them do not.
        const std::filesystem::path folder = editor_test::bundled_font_folder();
        const std::array<std::filesystem::path, 1> folders = {folder};
        testing::log_capture log = {};
        imgui_frame_scope scope{};
        typography type = {};
        theme value = midnight();
        value.fonts.size = STEPWISE_FONT_SIZE;
        CONJURE_REQUIRE_OK(type.try_rebuild(value, 3.0f, folders, MAX_RASTERIZER_DENSITY));
        const typography_report &report = type.report();
        CHECK(report.maxTextureSize == DEFAULT_MAX_TEXTURE_SIZE);
        CHECK(report.requestedDensity == MAX_RASTERIZER_DENSITY);
        // The alternates alone give way: the roles keep the display's density.
        CHECK(report.rasterizerDensity == MAX_RASTERIZER_DENSITY);
        CHECK_FALSE(report.fellBack);
        const ImFontAtlas &atlas = *ImGui::GetIO().Fonts;
        CHECK(report.textureSize == math::uvec2(4096, 16384));
        CHECK(report.textureSize == math::uvec2(atlas.TexWidth, atlas.TexHeight));
        CHECK(type.shapes(type_role::MONO));
        CHECK_FALSE(type.shapes(type_role::MONO_SMALL));
        CHECK_FALSE(type.shapes(type_role::LOG));
        CHECK(type.cells(type_role::LOG, "a -> b") == "a -> b");
        CHECK(type.font(type_role::LOG)->FindGlyphNoFallback(static_cast<ImWchar>(0xE000)) == nullptr);
        CHECK(unplaced_rectangles(atlas) == 0);
        CHECK(lost_glyphs(atlas) == 0);
        CHECK(log.count(core::log_level::WARN) == 1);
        CHECK(log.contains(core::log_level::WARN, "no code ligatures in the mono_small and log text"));
        CHECK(log.contains(
          core::log_level::WARN,
          "would make the font texture 4096 x 32768, past the GPU's limit of 16384 a side"
        ));
        // The same bake again says nothing new.
        CONJURE_REQUIRE_OK(type.try_rebuild(value, 3.0f, folders, MAX_RASTERIZER_DENSITY));
        CHECK(log.count(core::log_level::WARN) == 1);

        // A GPU that takes a texture as tall as ImGui packs into keeps every alternate: the limit alone refused them.
        CONJURE_REQUIRE_OK(type.try_rebuild(value, 3.0f, folders, MAX_RASTERIZER_DENSITY, 32768));
        for (const type_role role : MONO_ROLES) {
            CAPTURE(to_string(role));
            CHECK(type.shapes(role));
        }
        CHECK(type.report().maxTextureSize == 32768);
        CHECK(type.report().textureSize == math::uvec2(4096, 32768));
        CHECK(log.count(core::log_level::WARN) == 1);
    }

    TEST_CASE("typography - a 4096 texture lowers the rasterizer density a whole step at a time until the atlas fits") {
        // Kit scale 5.3 on a GPU that takes 4096 (the least Vulkan allows): without the alternates the roles need
        // 4096 x 16384 at density 4 (13350 rows) and 4096 x 8192 at 3 (7571); at 2 they fit 4096 x 4096 (3378). The
        // text keeps its layout.
        const std::filesystem::path folder = editor_test::bundled_font_folder();
        const std::array<std::filesystem::path, 1> folders = {folder};
        testing::log_capture log = {};
        imgui_frame_scope scope{};
        typography type = {};
        theme value = midnight();
        value.fonts.size = STEPWISE_FONT_SIZE;
        constexpr u32 LIMIT = 4096;
        // Density 1 fits with every alternate (2048 x 4096), and is the layout every density keeps.
        CONJURE_REQUIRE_OK(type.try_rebuild(value, 3.0f, folders, 1.0f, LIMIT));
        CHECK(type.report().rasterizerDensity == 1.0f);
        CHECK(type.report().textureSize == math::uvec2(2048, 4096));
        CHECK(type.shapes(type_role::LOG));
        CHECK(log.count(core::log_level::WARN) == 0);
        const std::array<role_layout, TYPE_ROLE_COUNT> layout = layout_of(type);

        CONJURE_REQUIRE_OK(type.try_rebuild(value, 3.0f, folders, MAX_RASTERIZER_DENSITY, LIMIT));
        const typography_report &report = type.report();
        CHECK(report.maxTextureSize == LIMIT);
        CHECK(report.requestedDensity == MAX_RASTERIZER_DENSITY);
        CHECK(report.rasterizerDensity == 2.0f);
        CHECK_FALSE(report.fellBack);
        const ImFontAtlas &atlas = *ImGui::GetIO().Fonts;
        CHECK(report.textureSize == math::uvec2(4096, 4096));
        CHECK(report.textureSize == math::uvec2(atlas.TexWidth, atlas.TexHeight));
        for (usize index = 0; index < TYPE_ROLE_COUNT; ++index) {
            const type_role role = static_cast<type_role>(index);
            CAPTURE(to_string(role));
            CHECK(type.font(role)->Sources->RasterizerDensity == 2.0f);
        }
        // The editor's own UI and code fonts never scale: they stay at density 1.
        CHECK(atlas.Fonts[0]->Sources->RasterizerDensity == 1.0f);
        CHECK(atlas.Fonts[1]->Sources->RasterizerDensity == 1.0f);
        // The alternates gave way first, in every mono role.
        for (const type_role role : MONO_ROLES) {
            CAPTURE(to_string(role));
            CHECK_FALSE(type.shapes(role));
        }
        check_layout(layout_of(type), layout);
        CHECK(lost_glyphs(atlas) == 0);
        CHECK(log.count(core::log_level::WARN) == 2);
        CHECK(log.contains(core::log_level::WARN, "no code ligatures in the mono, mono_small and log text"));
        CHECK(log.contains(
          core::log_level::WARN,
          "the type roles need a font texture of 4096 x 16384 at rasterizer density 4, past the GPU's limit of 4096 a "
          "side; they are rasterised at density 2 instead"
        ));

        // Density 3 and 2.5 do not fit either and land on 2; once said, nothing is said again.
        for (const f32 density : {3.0f, 2.5f}) {
            CAPTURE(density);
            CONJURE_REQUIRE_OK(type.try_rebuild(value, 3.0f, folders, density, LIMIT));
            CHECK(type.report().requestedDensity == density);
            CHECK(type.report().rasterizerDensity == 2.0f);
            CHECK(type.report().textureSize == math::uvec2(4096, 4096));
        }
        CHECK(log.count(core::log_level::WARN) == 2);
        // Asked for 2 the roles keep it, and MONO keeps its alternates: nothing gave way but LOG's and MONO_SMALL's.
        CONJURE_REQUIRE_OK(type.try_rebuild(value, 3.0f, folders, 2.0f, LIMIT));
        CHECK(type.report().rasterizerDensity == 2.0f);
        CHECK(type.shapes(type_role::MONO));
        CHECK_FALSE(type.shapes(type_role::LOG));

        // Another typography says it for itself, with the size density 3 needs.
        testing::log_capture fresh = {};
        typography other = {};
        CONJURE_REQUIRE_OK(other.try_rebuild(value, 3.0f, folders, 3.0f, LIMIT));
        CHECK(fresh.count(core::log_level::WARN) == 2);
        CHECK(fresh.contains(
          core::log_level::WARN,
          "a font texture of 4096 x 8192 at rasterizer density 3, past the GPU's limit of 4096 a side; they are "
          "rasterised at density 2 instead"
        ));

        // The largest type, kit scale 6, does not fit at 2 either (4361 rows): it lands on 1.
        theme largest = midnight();
        largest.fonts.size = MAX_FONT_SIZE;
        CONJURE_REQUIRE_OK(type.try_rebuild(largest, 3.0f, folders, 2.0f, LIMIT));
        CHECK(type.report().scale == MAX_KIT_SCALE);
        CHECK(type.report().rasterizerDensity == 1.0f);
        CHECK(type.report().textureSize == math::uvec2(2048, 4096));
    }

    TEST_CASE("typography - a texture too small even at density 1 rasterises the type below its size, same layout") {
        // The steps below density 1 halve the raster: the default theme on a 512 texture needs 512 x 1024 at density
        // 1 and fits at 1/2; kit scale 6 on a 1024 texture needs 2048 x 4096 at 1 (2313 rows), more than 1024 at 1/2
        // (1434), and fits at 1/4 (824). ImGui rasterises the glyphs smaller and draws them at their size: the text
        // keeps its size and place.
        const std::filesystem::path folder = editor_test::bundled_font_folder();
        const std::array<std::filesystem::path, 1> folders = {folder};
        imgui_frame_scope scope{};
        struct setting {
            f32 fontSize = 0.0f;
            f32 uiScale = 0.0f;
            u32 limit = 0;
            f32 rasterised = 0.0f;
            std::string_view needed = {};
        };
        for (const setting &entry : {
          setting{13.0f, 1.0f, 512, 0.5f, "512 x 1024"},
          setting{MAX_FONT_SIZE, 3.0f, 1024, MIN_RASTERIZER_DENSITY, "2048 x 4096"},
        }) {
            CAPTURE(entry.limit);
            testing::log_capture log = {};
            typography type = {};
            theme value = midnight();
            value.fonts.size = entry.fontSize;
            CONJURE_REQUIRE_OK(type.try_rebuild(value, entry.uiScale, folders));
            CHECK(log.count(core::log_level::WARN) == 0);
            const std::array<role_layout, TYPE_ROLE_COUNT> layout = layout_of(type);
            const std::vector<drawn_quad> sharp = draw_quads(scope, type, type_role::BODY, "Hello world");

            CONJURE_REQUIRE_OK(type.try_rebuild(value, entry.uiScale, folders, 1.0f, entry.limit));
            const typography_report &report = type.report();
            CHECK(report.rasterizerDensity == entry.rasterised);
            CHECK_FALSE(report.fellBack);
            CHECK(report.textureSize == math::uvec2(entry.limit, entry.limit));
            CHECK(type.font(type_role::BODY)->Sources->RasterizerDensity == entry.rasterised);
            check_layout(layout_of(type), layout);
            // The text draws, a quad per letter, in the same places to within a texel of the coarser raster.
            const std::vector<drawn_quad> coarse = draw_quads(scope, type, type_role::BODY, "Hello world");
            REQUIRE(coarse.size() == sharp.size());
            REQUIRE_FALSE(coarse.empty());
            for (usize index = 0; index < coarse.size(); ++index) {
                CAPTURE(index);
                CHECK(std::abs(coarse[index].left - sharp[index].left) <= 1.0f / entry.rasterised);
            }
            CHECK(log.count(core::log_level::WARN) == 2);
            CHECK(log.contains(core::log_level::WARN, "no code ligatures in the mono, mono_small and log text"));
            const std::string rasterised = std::format(
              "the type roles need a font texture of {} even at rasterizer density 1, past the GPU's limit of {} a "
              "side; they are rasterised at {} % of their size, so text keeps its size and draws coarser",
              entry.needed,
              entry.limit,
              static_cast<i32>(entry.rasterised * 100.0f)
            );
            CHECK(log.contains(core::log_level::WARN, rasterised));
        }

        // From density 4, every step is taken and said once: the alternates, the density, the raster scale.
        testing::log_capture log = {};
        typography type = {};
        theme value = midnight();
        value.fonts.size = MAX_FONT_SIZE;
        CONJURE_REQUIRE_OK(type.try_rebuild(value, 3.0f, folders, MAX_RASTERIZER_DENSITY, 1024));
        CHECK(type.report().requestedDensity == MAX_RASTERIZER_DENSITY);
        CHECK(type.report().rasterizerDensity == MIN_RASTERIZER_DENSITY);
        CHECK(log.count(core::log_level::WARN) == 3);
        CHECK(log.contains(core::log_level::WARN, "they are rasterised at density 1 instead"));
        CHECK(log.contains(core::log_level::WARN, "they are rasterised at 25 % of their size"));
        CONJURE_REQUIRE_OK(type.try_rebuild(value, 3.0f, folders, MAX_RASTERIZER_DENSITY, 1024));
        CHECK(log.count(core::log_level::WARN) == 3);
    }

    TEST_CASE("typography - a texture no raster scale fits gives every role ImGui's built-in font, which still draws") {
        // Kit scale 6 needs 1024 x 1024 even at a quarter of its size; a 512 texture takes ImGui's built-in font.
        const std::filesystem::path folder = editor_test::bundled_font_folder();
        const std::array<std::filesystem::path, 1> folders = {folder};
        testing::log_capture log = {};
        imgui_frame_scope scope{};
        typography type = {};
        theme value = midnight();
        value.fonts.size = MAX_FONT_SIZE;
        CONJURE_REQUIRE_OK(type.try_rebuild(value, 3.0f, folders, 1.0f, 512));
        const typography_report &report = type.report();
        CHECK(report.fellBack);
        CHECK(report.maxTextureSize == 512);
        CHECK(report.rasterizerDensity == 1.0f);
        CHECK(report.fonts.ui.empty());
        CHECK(type.ligatures() == nullptr);
        const ImFontAtlas &atlas = *ImGui::GetIO().Fonts;
        REQUIRE(atlas.Fonts.Size == 2);
        CHECK(find_chrome_font(atlas) == atlas.Fonts[1]);
        CHECK(report.textureSize == math::uvec2(atlas.TexWidth, atlas.TexHeight));
        CHECK(report.textureSize.x <= 512);
        CHECK(report.textureSize.y <= 512);
        for (usize index = 0; index < TYPE_ROLE_COUNT; ++index) {
            CHECK(type.font(static_cast<type_role>(index)) == atlas.Fonts[0]);
        }
        CHECK(draw_quads(scope, type, type_role::BODY, "abc").size() == 3);
        CHECK(log.count(core::log_level::WARN) == 2);
        CHECK(log.contains(core::log_level::WARN, "no code ligatures in the mono, mono_small and log text"));
        CHECK(log.contains(
          core::log_level::WARN,
          "the type roles need a font texture of 1024 x 1024 even rasterised at 25 % of their size, past the GPU's "
          "limit of 512 a side; the editor uses ImGui's built-in font"
        ));

        // A limit of 0 is no limit given: the default.
        CONJURE_REQUIRE_OK(type.try_rebuild(midnight(), 1.0f, folders, 1.0f, 0));
        CHECK(type.report().maxTextureSize == DEFAULT_MAX_TEXTURE_SIZE);
        CHECK_FALSE(type.report().fellBack);
        CHECK(type.shapes(type_role::LOG));
    }

    TEST_CASE("typography - an atlas another builder builds is checked once built, and gives way from there") {
        // predict_packing does not know another builder, so nothing is foreseen: each attempt is built, and a texture
        // past the limit (2048 x 4096 at density 1, more than 1024 at 1/2) takes the next step, as when foreseen.
        const std::filesystem::path folder = editor_test::bundled_font_folder();
        const std::array<std::filesystem::path, 1> folders = {folder};
        testing::log_capture log = {};
        imgui_frame_scope scope{};
        ImFontAtlas *atlas = ImGui::GetIO().Fonts;
        atlas->FontBuilderIO = &COUNTING_BUILDER;
        sCountedBuilds = 0;
        typography type = {};
        theme value = midnight();
        value.fonts.size = MAX_FONT_SIZE;
        const core::result<void> rebuilt = type.try_rebuild(value, 3.0f, folders, 1.0f, 1024);
        atlas->FontBuilderIO = nullptr;
        CONJURE_REQUIRE_OK(rebuilt);
        CHECK(sCountedBuilds == 3);
        CHECK(type.report().rasterizerDensity == MIN_RASTERIZER_DENSITY);
        CHECK(type.report().textureSize == math::uvec2(1024, 1024));
        CHECK(type.report().textureSize == math::uvec2(atlas->TexWidth, atlas->TexHeight));
        CHECK_FALSE(type.report().fellBack);
        CHECK(type.built());
        // The alternates were never reserved for an atlas whose packing is not foreseen, so only the raster scale
        // is said.
        CHECK_FALSE(type.shapes(type_role::LOG));
        CHECK(log.count(core::log_level::WARN) == 1);
        CHECK(log.contains(core::log_level::WARN, "a font texture of 2048 x 4096 even at rasterizer density 1"));
    }

    TEST_CASE("typography - the advance check turns the ligatures off with one warning") {
        testing::log_capture log = {};
        testing::temp_directory directory = {};
        const std::filesystem::path fonts = directory.path() / "fonts";
        write_inter(fonts);
        testing::ligature_font_options options = {};
        options.calt.wideAlternate = true;
        write_ligature_fira(fonts, options);
        imgui_frame_scope scope{};
        typography type = {};
        const std::array<std::filesystem::path, 1> folders = {fonts};
        CONJURE_REQUIRE_OK(type.try_rebuild(midnight(), 1.0f, folders));
        CHECK(type.report().ligatures == kit::text::ligature_state::ADVANCE_MISMATCH);
        REQUIRE(type.ligatures() != nullptr);
        CHECK_FALSE(type.ligatures()->active());
        CHECK(log.count(core::log_level::WARN) == 1);
        CHECK(log.contains(core::log_level::WARN, "cell width"));
        for (const type_role role : MONO_ROLES) {
            CHECK_FALSE(type.shapes(role));
            CHECK(type.cells(role, "a -> x") == "a -> x");
        }
        CHECK(type.font(type_role::MONO)->FindGlyphNoFallback(static_cast<ImWchar>(0xE000)) == nullptr);
        CONJURE_REQUIRE_OK(type.try_rebuild(midnight(), 1.0f, folders));
        CHECK(log.count(core::log_level::WARN) == 1);
    }

    TEST_CASE("typography - refused alternates warn once per typography and font file, whatever role or rebake") {
        testing::log_capture log = {};
        testing::temp_directory directory = {};
        const std::filesystem::path fonts = directory.path() / "fonts";
        write_inter(fonts);
        // The "==" alternate 29.9 em tall: no mono role bakes this font's alternates, at any size.
        std::vector<std::byte> hostile = testing::make_ligature_font();
        const u16 equalEqual = testing::glyph_id(testing::ligature_glyph::EQUAL_EQUAL_LIGA);
        testing::set_glyph_box(hostile, equalEqual, -500, 100, 500, 30000);
        editor_test::write_bytes(fonts / "FiraCode-Regular.ttf", hostile);
        editor_test::write_bytes(fonts / "JetBrainsMono-Regular.ttf", hostile);
        imgui_frame_scope scope{};
        typography type = {};
        const std::array<std::filesystem::path, 1> folders = {fonts};
        for (const f32 uiScale : {1.0f, 1.5f, 2.0f, 1.0f}) {
            CAPTURE(uiScale);
            CONJURE_REQUIRE_OK(type.try_rebuild(midnight(), uiScale, folders));
            CHECK(type.report().ligatures == kit::text::ligature_state::ACTIVE);
            for (const type_role role : MONO_ROLES) {
                CAPTURE(to_string(role));
                CHECK_FALSE(type.shapes(role));
                CHECK(type.cells(role, "a == x") == "a == x");
            }
        }
        CHECK(log.count(core::log_level::WARN) == 1);
        CHECK(log.contains(core::log_level::WARN, "no code ligatures in the mono, mono_small and log text"));
        CHECK(log.contains(core::log_level::WARN, "FiraCode-Regular.ttf"));
        CHECK(log.contains(core::log_level::WARN, "more than the 4 em"));

        // Another font file is a font of its own, and another typography has not said it yet.
        theme jetBrains = midnight();
        jetBrains.fonts.mono = "JetBrains Mono";
        CONJURE_REQUIRE_OK(type.try_rebuild(jetBrains, 1.0f, folders));
        CHECK_FALSE(type.shapes(type_role::LOG));
        CHECK(log.count(core::log_level::WARN) == 2);
        CHECK(log.contains(core::log_level::WARN, "JetBrainsMono-Regular.ttf"));
        CONJURE_REQUIRE_OK(type.try_rebuild(jetBrains, 1.5f, folders));
        CHECK(log.count(core::log_level::WARN) == 2);
        typography other = {};
        CONJURE_REQUIRE_OK(other.try_rebuild(midnight(), 1.0f, folders));
        CHECK(log.count(core::log_level::WARN) == 3);
    }

    TEST_CASE("typography - refused alternates warn once per font file when the refused roles change between rebakes") {
        testing::log_capture log = {};
        testing::temp_directory directory = {};
        const std::filesystem::path fonts = directory.path() / "fonts";
        write_inter(fonts);
        // 6400 alternates, each a box 400 x 600 units, in a texture 256 wide (TexDesiredWidth, which the rebuild
        // keeps) on a GPU that takes one as tall as ImGui packs into, so ImGui's own height decides: at kit scale 4.5
        // MONO's fit and no other role's beside them; at 5.75 MONO's do not, MONO_SMALL's (11 px) do, in 32313 of the
        // 32768 rows, and LOG's not beside them. The refused roles change; the font, and its one warning, do not.
        testing::ligature_font_options options = {};
        options.gsub = testing::build_chained_generations_gsub(800);
        options.extraGlyphs = 6400;
        options.extraGlyphsInked = true;
        write_ligature_fira(fonts, options);
        imgui_frame_scope scope{};
        ImGui::GetIO().Fonts->TexDesiredWidth = 256;
        typography type = {};
        const std::array<std::filesystem::path, 1> folders = {fonts};
        constexpr u32 TALLEST = static_cast<u32>(kit::text::ATLAS_MAX_HEIGHT);
        CONJURE_REQUIRE_OK(type.try_rebuild(midnight(), 4.5f, folders, 1.0f, TALLEST));
        REQUIRE(type.ligatures() != nullptr);
        REQUIRE(type.ligatures()->alternates().size() == 6400);
        CHECK(type.shapes(type_role::MONO));
        CHECK_FALSE(type.shapes(type_role::MONO_SMALL));
        CHECK_FALSE(type.shapes(type_role::LOG));
        CHECK(log.count(core::log_level::WARN) == 1);
        CHECK(log.contains(core::log_level::WARN, "no code ligatures in the mono_small and log text"));
        CHECK(log.contains(core::log_level::WARN, "6400 alternate glyphs would not fit the font texture"));

        CONJURE_REQUIRE_OK(type.try_rebuild(midnight(), 5.75f, folders, 1.0f, TALLEST));
        CHECK_FALSE(type.shapes(type_role::MONO));
        CHECK(type.shapes(type_role::MONO_SMALL));
        CHECK_FALSE(type.shapes(type_role::LOG));
        CHECK(log.count(core::log_level::WARN) == 1);
        ImGui::GetIO().Fonts->TexDesiredWidth = 0;
    }

    TEST_CASE("typography - a damaged GSUB draws plainly with one warning, a skipped lookup with one INFO") {
        testing::log_capture log = {};
        testing::temp_directory directory = {};
        const std::filesystem::path fonts = directory.path() / "fonts";
        write_inter(fonts);
        SUBCASE("damaged") {
            testing::ligature_font_options options = {};
            options.gsub = testing::build_gsub(testing::make_standard_calt());
            options.gsub[0] = std::byte{0x07};
            write_ligature_fira(fonts, options);
            imgui_frame_scope scope{};
            typography type = {};
            const std::array<std::filesystem::path, 1> folders = {fonts};
            CONJURE_REQUIRE_OK(type.try_rebuild(midnight(), 1.0f, folders));
            CHECK(type.report().ligatures == kit::text::ligature_state::MALFORMED);
            CHECK(log.count(core::log_level::WARN) == 1);
            CHECK(log.contains(core::log_level::WARN, "GSUB"));
            CHECK_FALSE(type.shapes(type_role::LOG));
        }
        SUBCASE("skipped") {
            testing::ligature_font_options options = {};
            options.calt.unsupportedLookup = true;
            write_ligature_fira(fonts, options);
            imgui_frame_scope scope{};
            typography type = {};
            const std::array<std::filesystem::path, 1> folders = {fonts};
            CONJURE_REQUIRE_OK(type.try_rebuild(midnight(), 1.0f, folders));
            CHECK(type.report().ligatures == kit::text::ligature_state::ACTIVE);
            CHECK(log.count(core::log_level::WARN) == 0);
            CHECK(log.count(core::log_level::INFO) == 1);
            CHECK(log.contains(core::log_level::INFO, "9 (type 4)"));
            CHECK(type.shapes(type_role::LOG));
        }
    }

    TEST_CASE("typography - codeLigatures off draws the plain glyphs and rebakes nothing") {
        testing::temp_directory directory = {};
        const std::filesystem::path fonts = directory.path() / "fonts";
        write_inter(fonts);
        write_ligature_fira(fonts);
        imgui_frame_scope scope{};
        typography type = {};
        const std::array<std::filesystem::path, 1> folders = {fonts};
        CONJURE_REQUIRE_OK(type.try_rebuild(midnight(), 1.0f, folders));
        CHECK(type.code_ligatures());
        type.set_code_ligatures(false);
        CHECK_FALSE(type.code_ligatures());
        CHECK(type.builds() == 1);
        for (const type_role role : MONO_ROLES) {
            CHECK_FALSE(type.shapes(role));
            CHECK(type.cells(role, "x == x") == "x == x");
        }
        const std::vector<drawn_quad> plain = draw_quads(scope, type, type_role::LOG, "x==x");
        CHECK(plain.size() == 4);
        type.set_code_ligatures(true);
        CHECK(draw_quads(scope, type, type_role::LOG, "x==x").size() == 3);
    }

    TEST_CASE("typography - a private-use character an alternate is baked under draws as U+FFFD, ligatures on or off") {
        testing::temp_directory directory = {};
        const std::filesystem::path fonts = directory.path() / "fonts";
        write_inter(fonts);
        write_ligature_fira(fonts);
        imgui_frame_scope scope{};
        typography type = {};
        const std::array<std::filesystem::path, 1> folders = {fonts};
        CONJURE_REQUIRE_OK(type.try_rebuild(midnight(), 1.0f, folders));
        REQUIRE(type.ligatures() != nullptr);
        REQUIRE(type.ligatures()->alternates().size() >= 2);
        REQUIRE(type.ligatures()->masked(static_cast<char32_t>(kit::text::FIRST_PRIVATE_CODEPOINT + 1)));
        REQUIRE_FALSE(type.ligatures()->masked(static_cast<char32_t>(0xF8FF)));
        // U+E000 and U+E001 hold the "->" alternates; U+F8FF, past them, is the font's to draw (here its fallback).
        const std::string_view masked = "a \xEE\x80\x80\xEE\x80\x81 \xEF\xA3\xBF";
        const std::string_view replaced = "a \xEF\xBF\xBD\xEF\xBF\xBD \xEF\xA3\xBF";
        const std::string_view maskedCells = "x\xEE\x80\x80\xEE\x80\x81x";
        const std::string_view fallbackCells = "x\xEF\xBF\xBD\xEF\xBF\xBDx";
        for (const bool ligatures : {true, false}) {
            CAPTURE(ligatures);
            type.set_code_ligatures(ligatures);
            for (const type_role role : MONO_ROLES) {
                CAPTURE(to_string(role));
                CHECK(type.cells(role, masked) == replaced);
                // Text without such a character draws as it is, and the UI roles hold no alternates.
                CHECK(type.cells(role, "a \xEF\xA3\xBF") == "a \xEF\xA3\xBF");
            }
            CHECK(type.cells(type_role::BODY, masked) == masked);

            // Drawn: each masked cell is the fallback glyph's quad, never an alternate's.
            const std::vector<drawn_quad> drawn = draw_quads(scope, type, type_role::MONO, maskedCells);
            const std::vector<drawn_quad> fallback = draw_quads(scope, type, type_role::MONO, fallbackCells);
            REQUIRE(drawn.size() == fallback.size());
            for (usize index = 0; index < drawn.size(); ++index) {
                CAPTURE(index);
                CHECK(drawn[index].left == fallback[index].left);
                CHECK(drawn[index].uv.x == fallback[index].uv.x);
                CHECK(drawn[index].uv.y == fallback[index].uv.y);
            }
        }
        // With the ligatures off a masked text is a plain run of its own, cached apart from the shaped ones.
        type.set_code_ligatures(false);
        const usize runs = type.runs().size();
        std::string_view cells = {};
        CONJURE_CHECK_NO_ALLOCATIONS(cells = type.cells(type_role::LOG, masked));
        CHECK(cells == replaced);
        CHECK(type.runs().size() == runs);
    }

    TEST_CASE("typography - a masked character in text that is not valid UTF-8 draws as U+FFFD, ligatures on or off") {
        testing::temp_directory directory = {};
        const std::filesystem::path fonts = directory.path() / "fonts";
        write_inter(fonts);
        write_ligature_fira(fonts);
        imgui_frame_scope scope{};
        typography type = {};
        const std::array<std::filesystem::path, 1> folders = {fonts};
        CONJURE_REQUIRE_OK(type.try_rebuild(midnight(), 1.0f, folders));
        REQUIRE(type.ligatures() != nullptr);
        REQUIRE(type.ligatures()->masked(static_cast<char32_t>(kit::text::FIRST_PRIVATE_CODEPOINT + 1)));
        // A stray byte, a character cut short, and a lead byte whose next bytes do not continue it, which ImGui
        // decodes as one damaged character taking them along (so the U+E000 bytes it swallows are no character):
        // the valid U+E000 and U+E001 ImGui does decode are masked, and the text draws plainly otherwise.
        struct sample {
            std::string_view text = {};
            std::string_view cells = {};
        };
        const std::array<sample, 3> samples = {
          sample{"a \xEE\x80\x80 \xFF -> x", "a \xEF\xBF\xBD \xFF -> x"},
          sample{"\xEE\x80\x81\xE2\x80", "\xEF\xBF\xBD\xE2\x80"},
          sample{"\xE2\xEE\x80\x80 \xEE\x80\x81", "\xE2\xEE\x80\x80 \xEF\xBF\xBD"},
        };
        for (const bool ligatures : {true, false}) {
            CAPTURE(ligatures);
            type.set_code_ligatures(ligatures);
            for (const type_role role : MONO_ROLES) {
                CAPTURE(to_string(role));
                for (const sample &entry : samples) {
                    CAPTURE(entry.text);
                    CHECK(type.cells(role, entry.text) == entry.cells);
                }
            }

            // Drawn: the masked cell is the fallback glyph's, never the "->" ligature glyph's quad.
            const std::vector<drawn_quad> drawn = draw_quads(scope, type, type_role::MONO, "x\xEE\x80\x81\xFFx");
            const std::vector<drawn_quad> fallback = draw_quads(scope, type, type_role::MONO, "x\xEF\xBF\xBD\xFFx");
            REQUIRE(drawn.size() == fallback.size());
            for (usize index = 0; index < drawn.size(); ++index) {
                CAPTURE(index);
                CHECK(drawn[index].left == fallback[index].left);
                CHECK(drawn[index].uv.x == fallback[index].uv.x);
                CHECK(drawn[index].uv.y == fallback[index].uv.y);
            }
        }
    }

    TEST_CASE("typography - a steady text is shaped once and found in the cache without allocating") {
        testing::temp_directory directory = {};
        const std::filesystem::path fonts = directory.path() / "fonts";
        write_inter(fonts);
        write_ligature_fira(fonts);
        imgui_frame_scope scope{};
        typography type = {};
        const std::array<std::filesystem::path, 1> folders = {fonts};
        CONJURE_REQUIRE_OK(type.try_rebuild(midnight(), 1.0f, folders));
        const std::string_view line = "x == 0 -> a != x";
        (void) draw_quads(scope, type, type_role::LOG, line);
        (void) draw_quads(scope, type, type_role::LOG, line);
        CHECK(type.runs().misses() == 1);
        CHECK(type.runs().hits() == 1);
        std::string_view cells = {};
        CONJURE_CHECK_NO_ALLOCATIONS(cells = type.cells(type_role::LOG, line));
        CHECK(cells != line);
        // The same text in another role is its own run; a rebake forgets them all.
        (void) type.cells(type_role::MONO, line);
        CHECK(type.runs().size() == 2);
        CONJURE_REQUIRE_OK(type.try_rebuild(midnight(), 1.0f, folders));
        CHECK(type.runs().size() == 0);
    }

    TEST_CASE("typography - an ellipsis cuts the text at a character boundary before shaping") {
        testing::temp_directory directory = {};
        const std::filesystem::path fonts = directory.path() / "fonts";
        write_inter(fonts);
        write_ligature_fira(fonts);
        imgui_frame_scope scope{};
        typography type = {};
        const std::array<std::filesystem::path, 1> folders = {fonts};
        CONJURE_REQUIRE_OK(type.try_rebuild(midnight(), 1.0f, folders));
        const f32 cell = type.cell_width(type_role::MONO);
        REQUIRE(cell == doctest::Approx(7.0f));

        // The test font has no U+2026, so three dots (three cells) end the text: 5 cells leave room for 2 of "a====x".
        const std::vector<drawn_quad> cut = draw_quads(scope, type, type_role::MONO, "a====x", 5.0f * cell);
        REQUIRE(cut.size() == 5);
        // 'a', a lone '=' (the pair was cut in two, so it lost its ligature), then three dots; nothing past the width.
        const std::vector<drawn_quad> plain = draw_quads(scope, type, type_role::MONO, "a=...");
        REQUIRE(plain.size() == 5);
        for (usize index = 0; index < cut.size(); ++index) {
            CAPTURE(index);
            CHECK(cut[index].left == plain[index].left);
            CHECK(cut[index].uv.x == plain[index].uv.x);
            CHECK(cut[index].right <= 40.0f + 5.0f * cell);
        }
        // A text that fits draws whole and shaped; too little room for the dots draws nothing.
        CHECK(draw_quads(scope, type, type_role::MONO, "a==x", 4.0f * cell).size() == 3);
        CHECK(draw_quads(scope, type, type_role::MONO, "a====x", 2.0f * cell).empty());
        CHECK(draw_quads(scope, type, type_role::MONO, "a====x", 3.0f * cell).size() == 3);
    }

    TEST_CASE("typography - a text cut at words ends after the last whole one that fits, or inside the first") {
        CHECK(whole_words_length("Max fixed steps per frame", 17) == 15);
        CHECK(whole_words_length("Max fixed steps per frame", 16) == 15);
        // What fits ends with a word: all of it.
        CHECK(whole_words_length("Max fixed steps per frame", 15) == 15);
        CHECK(whole_words_length("Max fixed steps per frame", 14) == 9);
        CHECK(whole_words_length("Max fixed steps per frame", 25) == 25);
        CHECK(whole_words_length("Max  fixed", 7) == 3);
        // Not even the first word fits.
        CHECK(whole_words_length("Interpolation mode", 5) == 5);
        CHECK(whole_words_length(" Interpolation", 5) == 5);
        CHECK(whole_words_length("", 0) == 0);

        testing::temp_directory directory = {};
        const std::filesystem::path fonts = directory.path() / "fonts";
        write_inter(fonts);
        write_ligature_fira(fonts);
        imgui_frame_scope scope{};
        typography type = {};
        const std::array<std::filesystem::path, 1> folders = {fonts};
        CONJURE_REQUIRE_OK(type.try_rebuild(midnight(), 1.0f, folders));
        const f32 cell = type.cell_width(type_role::MONO);
        // Seven cells hold "a xx" and three dots (the test font has no U+2026): the only whole word is "a".
        const std::vector<drawn_quad> words =
          draw_quads(scope, type, type_role::MONO, "a xxxx a", 7.0f * cell, text_cut::WORDS);
        const std::vector<drawn_quad> plain = draw_quads(scope, type, type_role::MONO, "a...");
        REQUIRE(words.size() == plain.size());
        for (usize index = 0; index < words.size(); ++index) {
            CHECK(words[index].left == plain[index].left);
            CHECK(words[index].uv.x == plain[index].uv.x);
        }
        CHECK(draw_quads(scope, type, type_role::MONO, "a xxxx a", 7.0f * cell).size() == plain.size() + 2);
        CHECK(draw_quads(scope, type, type_role::MONO, "xxxxxxxx a", 5.0f * cell, text_cut::WORDS).size() == 5);
    }

    TEST_CASE("typography - an ellipsis in the bundled fonts is the U+2026 glyph") {
        const std::filesystem::path folder = editor_test::bundled_font_folder();
        const std::array<std::filesystem::path, 1> folders = {folder};
        testing::log_capture log = {};
        imgui_frame_scope scope{};
        typography type = {};
        CONJURE_REQUIRE_OK(type.try_rebuild(midnight(), 1.0f, folders));
        const std::string_view text = "a long label that does not fit its column";
        const f32 width = type.measure(type_role::BODY, text).x * 0.5f;
        const std::vector<drawn_quad> cut = draw_quads(scope, type, type_role::BODY, text, width);
        REQUIRE_FALSE(cut.empty());
        const ImFontGlyph *ellipsis = type.font(type_role::BODY)->FindGlyphNoFallback(static_cast<ImWchar>(0x2026));
        REQUIRE(ellipsis != nullptr);
        CHECK(cut.back().uv.x == doctest::Approx(ellipsis->U0));
        CHECK(cut.back().right <= 40.0f + width + 1.0f);
    }

    TEST_CASE("typography - draw hands ImGui's log the source text, never the shaped cells") {
        testing::temp_directory directory = {};
        const std::filesystem::path fonts = directory.path() / "fonts";
        write_inter(fonts);
        write_ligature_fira(fonts);
        imgui_frame_scope scope{};
        typography type = {};
        const std::array<std::filesystem::path, 1> folders = {fonts};
        CONJURE_REQUIRE_OK(type.try_rebuild(midnight(), 1.0f, folders));
        scope.begin_frame();
        ImGui::Begin("logged");
        ImGui::LogToBuffer();
        ImDrawList *list = ImGui::GetWindowDrawList();
        type.draw(list, type_role::MONO, math::vec2(10.0f, 10.0f), INK, "a -> x != 0");
        type.draw(list, type_role::BODY, math::vec2(10.0f, 40.0f), INK, "a label");
        const f32 clip = 4.0f * type.cell_width(type_role::LOG);
        type.draw(list, type_role::LOG, math::vec2(10.0f, 70.0f), INK, "x == x == x", clip);
        const std::string logged = ImGui::GetCurrentContext()->LogBuffer.c_str();
        ImGui::LogFinish();
        ImGui::End();
        scope.end_frame();
        CHECK(logged.find("a -> x != 0") != std::string::npos);
        CHECK(logged.find("a label") != std::string::npos);
        // A clipped text logs whole, as ImGui's own ellipsis does.
        CHECK(logged.find("x == x == x") != std::string::npos);
        CHECK(logged.find("\xEE\x80") == std::string::npos);

        // One shaped text alone logs exactly its source.
        scope.begin_frame();
        ImGui::Begin("logged alone");
        ImGui::LogToBuffer();
        REQUIRE(type.cells(type_role::LOG, "x -> 0 == a") != "x -> 0 == a");
        type.draw(ImGui::GetWindowDrawList(), type_role::LOG, math::vec2(10.0f, 10.0f), INK, "x -> 0 == a");
        const std::string alone = ImGui::GetCurrentContext()->LogBuffer.c_str();
        ImGui::LogFinish();
        ImGui::End();
        scope.end_frame();
        CHECK(alone == "x -> 0 == a");
    }

    TEST_CASE("typography - draw snaps the origin and centres the glyphs in the role's line box") {
        testing::temp_directory directory = {};
        const std::filesystem::path fonts = directory.path() / "fonts";
        write_inter(fonts);
        write_ligature_fira(fonts);
        imgui_frame_scope scope{};
        typography type = {};
        const std::array<std::filesystem::path, 1> folders = {fonts};
        CONJURE_REQUIRE_OK(type.try_rebuild(midnight(), 1.0f, folders));
        scope.begin_frame();
        ImGui::Begin("snapped");
        ImDrawList *list = ImGui::GetForegroundDrawList();
        const int first = list->VtxBuffer.Size;
        // LOG: an 11.5 px font in a 19 px line box: 3.75 px of leading above, rounded with the origin.
        type.draw(list, type_role::LOG, math::vec2(10.4f, 20.3f), INK, "a");
        const std::vector<drawn_quad> quads = quads_of(*list, first);
        const f32 top = list->VtxBuffer.Size > first ? list->VtxBuffer[first].pos.y : 0.0f;
        ImGui::End();
        scope.end_frame();
        REQUIRE(quads.size() == 1);
        // The box glyph starts 100 units (1.15 px) right of the origin and its top 200 units below the ascender.
        ImFont *font = type.font(type_role::LOG);
        const ImFontGlyph *glyph = font->FindGlyphNoFallback(static_cast<ImWchar>('a'));
        REQUIRE(glyph != nullptr);
        CHECK(quads.front().left == doctest::Approx(10.0f + glyph->X0));
        CHECK(top == doctest::Approx(std::round(20.3f + (19.0f - font->FontSize) * 0.5f) + glyph->Y0));
        // Nothing is drawn without a draw list or a text.
        type.draw(nullptr, type_role::LOG, math::vec2(0.0f), INK, "a");
    }

    /*-------------------------------------------------------------------*/
    // The dock chrome's font (3.16.8, path 1)

    TEST_CASE("typography - the atlas ends with the dock chrome's zero-ink font, baked from the UI face") {
        const std::filesystem::path folder = editor_test::bundled_font_folder();
        const std::array<std::filesystem::path, 1> folders = {folder};
        for (const f32 uiScale : {1.0f, 1.5f}) {
            CAPTURE(uiScale);
            imgui_frame_scope scope{};
            typography type = {};
            CONJURE_REQUIRE_OK(type.try_rebuild(midnight(), uiScale, folders));
            const ImFontAtlas &atlas = *ImGui::GetIO().Fonts;
            ImFont *chrome = find_chrome_font(atlas);
            REQUIRE(chrome != nullptr);
            CHECK(type.report().chromeFont);
            CHECK(chrome == atlas.Fonts.back());
            CHECK(chrome != atlas.Fonts[0]);
            // The UI face, never ProggyClean, at the chrome's size exactly (ImGui would truncate 18 px to 18, 12.5 to
            // 12: the kit writes the exact size back).
            CHECK(chrome->Sources->FontDataSize == atlas.Fonts[0]->Sources->FontDataSize);
            CHECK(chrome->FontSize == doctest::Approx(CHROME_FONT_SIZE * uiScale));
            // Each spacer advances its power of two and draws nothing.
            for (u32 index = 0; index < CHROME_SPACER_COUNT; ++index) {
                CAPTURE(index);
                const ImWchar codepoint = static_cast<ImWchar>(CHROME_SPACER_FIRST + index);
                const ImFontGlyph *spacer = chrome->FindGlyphNoFallback(codepoint);
                REQUIRE(spacer != nullptr);
                CHECK(spacer->AdvanceX == doctest::Approx(static_cast<f32>(1u << index)));
                CHECK_FALSE(spacer->Visible);
            }
            // The blank is the fallback and the ellipsis: a letter, and a shrunk tab's "...", draw nothing and take no
            // room.
            CHECK(chrome->FallbackChar == static_cast<ImWchar>(CHROME_BLANK));
            CHECK(chrome->EllipsisChar == static_cast<ImWchar>(CHROME_BLANK));
            CHECK(chrome->EllipsisWidth == doctest::Approx(0.0f));
            // Through a const glyph, as above: Visible is a bit-field, which only a const reference binds to.
            const ImFontGlyph *letter = chrome->FindGlyph(static_cast<ImWchar>('A'));
            REQUIRE(letter != nullptr);
            CHECK_FALSE(letter->Visible);
            CHECK(chrome->CalcTextSizeA(chrome->FontSize, FLT_MAX, 0.0f, "Scene").x == doctest::Approx(0.0f));
            // Nothing in it has ink.
            for (const ImFontGlyph &glyph : chrome->Glyphs) {
                CHECK_FALSE(glyph.Visible);
            }
        }
    }

    TEST_CASE("typography - ensure_chrome_glyphs gives back the spacers a rebuild by someone else drops") {
        const std::filesystem::path folder = editor_test::bundled_font_folder();
        const std::array<std::filesystem::path, 1> folders = {folder};
        imgui_frame_scope scope{};
        typography type = {};
        CONJURE_REQUIRE_OK(type.try_rebuild(midnight(), 1.0f, folders));
        ImFontAtlas &atlas = *ImGui::GetIO().Fonts;
        // Another rebuild of the same sources drops every glyph added by hand.
        atlas.ClearTexData();
        REQUIRE(atlas.Build());
        ImFont *chrome = find_chrome_font(atlas);
        REQUIRE(chrome != nullptr);
        CHECK(chrome->FindGlyphNoFallback(static_cast<ImWchar>(CHROME_SPACER_FIRST)) == nullptr);
        CHECK(ensure_chrome_glyphs(*chrome));
        CHECK(chrome->FindGlyphNoFallback(static_cast<ImWchar>(CHROME_SPACER_FIRST)) != nullptr);
        CHECK(chrome->FindGlyphNoFallback(static_cast<ImWchar>(CHROME_BLANK)) != nullptr);
        CHECK(chrome->FallbackChar == static_cast<ImWchar>(CHROME_BLANK));
        // Calling it again adds nothing.
        const int glyphs = chrome->Glyphs.Size;
        CHECK(ensure_chrome_glyphs(*chrome));
        CHECK(chrome->Glyphs.Size == glyphs);
        // A font whose atlas is not built gets nothing.
        ImFontAtlas unbuilt = {};
        ImFontConfig config = {};
        constexpr std::string_view TAG = CHROME_FONT_TAG;
        std::copy_n(TAG.data(), TAG.size(), config.Name);
        ImFont *pending = unbuilt.AddFontDefault(&config);
        REQUIRE(pending != nullptr);
        CHECK_FALSE(ensure_chrome_glyphs(*pending));
        CHECK(pending->Glyphs.empty());
    }

    TEST_CASE("typography - find_chrome_font finds the font by its tag, and none in an atlas without it") {
        imgui_frame_scope scope{};
        ImFontAtlas atlas = {};
        CHECK(find_chrome_font(atlas) == nullptr);
        (void) atlas.AddFontDefault();
        CHECK(find_chrome_font(atlas) == nullptr);
        ImFontConfig config = {};
        constexpr std::string_view TAG = CHROME_FONT_TAG;
        std::copy_n(TAG.data(), TAG.size(), config.Name);
        ImFont *tagged = atlas.AddFontDefault(&config);
        CHECK(find_chrome_font(atlas) == tagged);
    }

    TEST_CASE("regression - phase3a polish-1 the stock UI and code fonts bake the ellipsis the shared texts end in") {
        // The panels the kit has not drawn yet (the Persist panel) show the shared texts of display_text.h in the
        // stock fonts, and a cut value ends in U+2026: without it the font draws its fallback, '?'.
        const std::filesystem::path folder = editor_test::bundled_font_folder();
        const std::array<std::filesystem::path, 1> folders = {folder};
        testing::log_capture log = {};
        imgui_frame_scope scope{};
        typography type = {};
        CONJURE_REQUIRE_OK(type.try_rebuild(midnight(), 1.0f, folders));
        const ImFontAtlas *atlas = ImGui::GetIO().Fonts;
        REQUIRE(atlas->Fonts.Size > 2);
        for (const int index : {0, 1}) {
            CAPTURE(index);
            ImFont *font = atlas->Fonts[index];
            CHECK(font->FindGlyphNoFallback(static_cast<ImWchar>(0x0041)) != nullptr);
            CHECK(font->FindGlyphNoFallback(static_cast<ImWchar>(0x00E9)) != nullptr);
            CHECK(font->FindGlyphNoFallback(static_cast<ImWchar>(0x2026)) != nullptr);
            CHECK(font->FindGlyphNoFallback(static_cast<ImWchar>(0x2192)) != nullptr);
        }
    }
}

/*---------------------------------------------------------------------------*/
// Phase 4: the code ligatures in the active edit field

TEST_SUITE("editor/kit/typography") {
    TEST_CASE("typography - a letter and its accent stored apart draw and measure as the one character they are") {
        const std::array<std::filesystem::path, 1> folders = {editor_test::bundled_font_folder()};
        imgui_frame_scope scope{};
        typography type = {};
        CONJURE_REQUIRE_OK(type.try_rebuild(midnight(), 1.0f, folders));
        constexpr std::string_view APART = "Vie\u0323\u0302t cafe\u0301 A\u030A";
        constexpr std::string_view TOGETHER = "Vi\u1EC7t caf\u00E9 \u00C5";
        for (usize index = 0; index < TYPE_ROLE_COUNT; ++index) {
            const type_role role = static_cast<type_role>(index);
            CAPTURE(to_string(role));
            CHECK(type.measure(role, APART).x == type.measure(role, TOGETHER).x);
            const std::vector<drawn_quad> apart = draw_quads(scope, type, role, APART);
            const std::vector<drawn_quad> together = draw_quads(scope, type, role, TOGETHER);
            REQUIRE(apart.size() == together.size());
            for (usize quad = 0; quad < apart.size(); ++quad) {
                CHECK(apart[quad].left == together[quad].left);
                CHECK(apart[quad].uv.x == together[quad].uv.x);
                CHECK(apart[quad].uv.y == together[quad].uv.y);
            }
        }
    }

    TEST_CASE("typography - an accent no character joins to its letter sits over it and moves no other letter") {
        const std::array<std::filesystem::path, 1> folders = {editor_test::bundled_font_folder()};
        imgui_frame_scope scope{};
        typography type = {};
        CONJURE_REQUIRE_OK(type.try_rebuild(midnight(), 2.0f, folders));
        const auto bounds = [&](type_role role, std::string_view text) {
            scope.begin_frame();
            ImDrawList *list = ImGui::GetForegroundDrawList();
            const int first = list->VtxBuffer.Size;
            type.draw(list, role, math::vec2(40.0f, 60.0f), INK, text);
            std::vector<ImVec4> quads = {};
            for (int index = first; index + 3 < list->VtxBuffer.Size; index += 4) {
                const ImVec2 low = list->VtxBuffer[index].pos;
                const ImVec2 high = list->VtxBuffer[index + 2].pos;
                quads.push_back(ImVec4(low.x, low.y, high.x, high.y));
            }
            scope.end_frame();
            return quads;
        };
        for (const type_role role : {type_role::BODY, type_role::MONO}) {
            CAPTURE(to_string(role));
            const std::vector<ImVec4> plain = bounds(role, "nvx");
            const std::vector<ImVec4> small = bounds(role, "nv\u0301x");
            const std::vector<ImVec4> below = bounds(role, "nx\u0323x");
            const std::vector<ImVec4> capital = bounds(role, "nV\u0301x");
            REQUIRE(plain.size() == 3);
            // The letters first, where they stand without the accent; then the accent.
            REQUIRE(small.size() == 4);
            for (usize index = 0; index < plain.size(); ++index) {
                CHECK(small[index].x == plain[index].x);
                CHECK(small[index].z == plain[index].z);
            }
            CHECK(type.measure(role, "nv\u0301x").x == type.measure(role, "nvx").x);
            // Centred on the v, over it.
            const ImVec4 &letter = small[1];
            const ImVec4 &accent = small[3];
            CHECK(std::abs((accent.x + accent.z) - (letter.x + letter.z)) < 0.1f);
            CHECK(accent.y < letter.y);
            CHECK((accent.y + accent.w) * 0.5f < letter.y + 1.0f);
            // Higher over a capital, by whole pixels.
            REQUIRE(capital.size() == 4);
            const f32 rise = accent.y - capital[3].y;
            CHECK(rise >= 1.0f);
            CHECK(rise == doctest::Approx(std::round(rise)));
            CHECK((capital[3].y + capital[3].w) * 0.5f < capital[1].y + 1.0f);
            // A dot below, under the x.
            REQUIRE(below.size() == 4);
            CHECK((below[3].y + below[3].w) * 0.5f > below[1].w - 1.0f);
        }
    }

    TEST_CASE("typography - a cut never parts an accent from its letter") {
        const std::array<std::filesystem::path, 1> folders = {editor_test::bundled_font_folder()};
        imgui_frame_scope scope{};
        typography type = {};
        CONJURE_REQUIRE_OK(type.try_rebuild(midnight(), 1.0f, folders));
        // Three letters of three bytes each, whose accents stand over and under them and take no room.
        for (const std::string_view sample : {"x\u0301x\u0301x\u0301", "x\u0323x\u0323x\u0323"}) {
            CAPTURE(sample);
            const f32 one = type.measure(type_role::BODY, "x").x;
            CHECK(type.fitting_length(type_role::BODY, sample, one * 0.9f) == 0);
            CHECK(type.fitting_length(type_role::BODY, sample, one) == 3);
            CHECK(type.fitting_length(type_role::BODY, sample, one * 1.9f) == 3);
            CHECK(type.fitting_length(type_role::BODY, sample, one * 2.0f) == 6);
            CHECK(type.fitting_length(type_role::BODY, sample, one * 9.0f) == sample.size());
            // The ellipsis follows the last whole letter, whose accent is drawn.
            const f32 clip = one * 1.2f + type.measure(type_role::BODY, "\u2026").x;
            CHECK(draw_quads(scope, type, type_role::BODY, sample, clip).size() == 3);
        }
        // A letter that becomes one character with its accent takes that one's room: a u with a horn is wider.
        constexpr std::string_view HORNED = "u\u031Bu\u031B";
        const f32 plain = type.measure(type_role::BODY, "u").x;
        const f32 horned = type.measure(type_role::BODY, "\u01B0").x;
        REQUIRE(horned > plain + 0.1f);
        CHECK(type.fitting_length(type_role::BODY, HORNED, plain) == 0);
        CHECK(type.fitting_length(type_role::BODY, HORNED, horned) == 3);
        CHECK(type.fitting_length(type_role::BODY, HORNED, horned + plain) == 3);
        CHECK(type.fitting_length(type_role::BODY, HORNED, horned * 2.0f) == HORNED.size());
    }

    TEST_CASE("typography - a text is measured, cut and drawn with its new characters from the first frame on") {
        const std::array<std::filesystem::path, 1> folders = {editor_test::bundled_font_folder()};
        imgui_frame_scope scope{};
        constexpr std::string_view SAMPLE = "\u0141\u00F3d\u017A Ti\u1EBFng Vi\u1EC7t \u20BF";
        typography type = {};
        CONJURE_REQUIRE_OK(type.try_rebuild(midnight(), 1.0f, folders));
        // Each role's first question about the text is another one; its answer never changes afterwards.
        const f32 width = type.measure(type_role::BODY, SAMPLE).x;
        const auto cuts = [&] {
            std::vector<usize> lengths = {};
            for (f32 room = 1.0f; room < 160.0f; room += 0.5f) {
                lengths.push_back(type.fitting_length(type_role::CONTROL, SAMPLE, room));
            }
            return lengths;
        };
        const std::vector<usize> fitting = cuts();
        const std::vector<drawn_quad> first = draw_quads(scope, type, type_role::CAPTION, SAMPLE, 70.0f);
        const usize added = type.added().size();
        CHECK(added > 0);
        type.prepare(type_role::BODY, SAMPLE);
        type.prepare(type_role::CONTROL, SAMPLE);
        CHECK(type.measure(type_role::BODY, SAMPLE).x == width);
        CHECK(cuts() == fitting);
        const std::vector<drawn_quad> second = draw_quads(scope, type, type_role::CAPTION, SAMPLE, 70.0f);
        CHECK(type.added().size() == added);
        REQUIRE(second.size() == first.size());
        for (usize index = 0; index < first.size(); ++index) {
            CHECK(second[index].left == first[index].left);
            CHECK(second[index].uv.x == first[index].uv.x);
            CHECK(second[index].uv.y == first[index].uv.y);
        }
        // Nothing drew the glyph of a missing character.
        const ImFontGlyph *missing = type.font(type_role::CAPTION)->FallbackGlyph;
        REQUIRE(missing != nullptr);
        for (const drawn_quad &quad : first) {
            CHECK((quad.uv.x != missing->U0 || quad.uv.y != missing->V0));
        }
    }

    TEST_CASE("typography - edit_cells draws the run that holds the caret plain, every other ligature joined") {
        const std::filesystem::path folder = editor_test::bundled_font_folder();
        const std::array<std::filesystem::path, 1> folders = {folder};
        imgui_frame_scope scope{};
        typography type = {};
        CONJURE_REQUIRE_OK(type.try_rebuild(midnight(), 1.0f, folders));
        REQUIRE(type.shapes(type_role::MONO));
        const std::string_view text = "a != b -> c";
        const std::string shaped(type.cells(type_role::MONO, text));
        REQUIRE(shaped != text);
        // The caret away from every changed cell: the shaped cells.
        CHECK(type.edit_cells(type_role::MONO, text, 0) == shaped);
        CHECK(type.edit_cells(type_role::MONO, text, 1) == shaped);
        CHECK(type.edit_cells(type_role::MONO, text, 6) == shaped);
        CHECK(type.edit_cells(type_role::MONO, text, text.size()) == shaped);
        // Touching "!=" from either side or inside it: that run plain, "->" still joined.
        const std::string arrow(type.cells(type_role::MONO, "->"));
        for (const usize caret : {usize{2}, usize{3}, usize{4}}) {
            CAPTURE(caret);
            const std::string cells(type.edit_cells(type_role::MONO, text, caret));
            CHECK(cells.starts_with("a != b "));
            CHECK(cells.ends_with(arrow + " c"));
        }
        // Touching "->": that one plain.
        const std::string cells(type.edit_cells(type_role::MONO, text, 9));
        CHECK(cells.ends_with("b -> c"));
        CHECK_FALSE(cells.starts_with("a != b"));
        // Typing "!", "=", "=": each step plain while the caret holds it.
        CHECK(type.edit_cells(type_role::MONO, "x !", 3) == "x !");
        CHECK(type.edit_cells(type_role::MONO, "x !=", 4) == "x !=");
        CHECK(type.edit_cells(type_role::MONO, "x !==", 5) == "x !==");
        CHECK(type.edit_cells(type_role::MONO, "x !== ", 6) == type.cells(type_role::MONO, "x !== "));
        // A caret past the text holds nothing; a role that does not shape draws the text as it is.
        CHECK(type.edit_cells(type_role::MONO, text, text.size() + 1) == shaped);
        CHECK(type.edit_cells(type_role::BODY, text, 3) == text);
        // Ligatures off: the plain glyphs wherever the caret is.
        type.set_code_ligatures(false);
        CHECK(type.edit_cells(type_role::MONO, text, 3) == text);
        CHECK(type.edit_cells(type_role::MONO, text, 0) == text);
        type.set_code_ligatures(true);
        // A steady edit allocates nothing.
        (void) type.edit_cells(type_role::MONO, text, 3);
        CONJURE_CHECK_NO_ALLOCATIONS((void) type.edit_cells(type_role::MONO, text, 3));
    }

    TEST_CASE("typography - edit_cells keeps a masked private-use character masked in the plain run") {
        testing::temp_directory directory = {};
        const std::filesystem::path fonts = directory.path() / "fonts";
        write_inter(fonts);
        write_ligature_fira(fonts);
        imgui_frame_scope scope{};
        typography type = {};
        const std::array<std::filesystem::path, 1> folders = {fonts};
        CONJURE_REQUIRE_OK(type.try_rebuild(midnight(), 1.0f, folders));
        REQUIRE(type.shapes(type_role::LOG));
        // U+E000 is an alternate's codepoint in the test font: drawn as U+FFFD, also inside the caret's plain run.
        const std::string text = "x==\xEE\x80\x80";
        const std::string cells(type.edit_cells(type_role::LOG, text, 3));
        CHECK(cells.find("\xEE\x80\x80") == std::string::npos);
        CHECK(cells.find("\xEF\xBF\xBD") != std::string::npos);
        CHECK(cells.starts_with("x=="));
    }
}
