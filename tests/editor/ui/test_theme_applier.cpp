#include "conjure/testing/doctest.h"

#include "conjure/testing/log_capture.h"
#include "conjure/testing/temp_directory.h"
#include "conjure/testing/truetype_builder.h"

#include "editor_test_support.h"

#include "kit/text/bundled_font_support.h"
#include "ui/draw_test_support.h"
#include "ui/font_test_support.h"
#include "ui/picture_test_support.h"

#include "editor/core/theme_colour_math.h"
#include "editor/kit/typography.h"

#include "conjure/core/log.h"
#include "conjure/core/math.h"
#include "conjure/editor/kit/kit_context.h"
#include "conjure/editor/kit/tokens.h"
#include "conjure/editor/play_controller.h"
#include "conjure/editor/theme.h"
#include "conjure/editor/theme_library.h"
#include "conjure/editor/ui/imgui_frame_scope.h"
#include "conjure/editor/ui/theme_applier.h"
#include "conjure/editor/user_settings.h"
#include "conjure/engine/engine_context.h"
#include "conjure/platform/null_backend.h"

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    #include "conjure/renderer/imgui_renderer.h"
    #include "conjure/renderer/renderer.h"
    #include "conjure/rhi/device.h"
#endif

#include <ImGuizmo.h>
#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <limits>
#include <numbers>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// theme_applier.h (docs/design/04_editor.md 3.15): the ImGuiCol table, the metrics, ImGuizmo's colours and the applier
// that keeps an ImGui context showing the theme.

using namespace conjure;
using namespace conjure::editor;
using namespace conjure::editor::ui;
using editor_test::packed_colour;
using editor_test::style_colour_of;

namespace {
    [[nodiscard]] const theme &builtin(std::string_view name) {
        const theme *found = find_builtin_theme(name);
        REQUIRE(found != nullptr);
        return *found;
    }

    [[nodiscard]] theme_colour colour(std::string_view text) {
        const std::optional<theme_colour> parsed = parse_theme_colour(text);
        REQUIRE(parsed.has_value());
        return *parsed;
    }

    [[nodiscard]] bool same(const ImVec4 &left, const ImVec4 &right) noexcept {
        return left.x == right.x && left.y == right.y && left.z == right.z && left.w == right.w;
    }

    [[nodiscard]] bool same(const ImVec2 &left, const ImVec2 &right) noexcept {
        return left.x == right.x && left.y == right.y;
    }

}

TEST_SUITE("editor/ui/theme_applier") {

    /*===========================================================================*/
    /*===========================================================================*/
    // The ImGuiCol table and the style

    TEST_CASE("apply_theme_style - writes every ImGui colour from the kit's stock table in the COMPAT look") {
        const theme &value = builtin("Midnight");
        ImGuiStyle style = ImGuiStyle();
        const ImVec4 sentinel(-1.0f, -1.0f, -1.0f, -1.0f);
        for (ImVec4 &entry : style.Colors) {
            entry = sentinel;
        }
        apply_theme_style(value, style, kit::stock_style::COMPAT);
        const kit::token_set tokens = kit::make_token_set(value);
        for (const kit::stock_colour &entry : kit::stock_colours()) {
            CAPTURE(entry.name);
            CHECK_FALSE(same(style.Colors[entry.index], sentinel));
            const theme_colour expected = kit::resolve_stock_colour(entry, tokens, kit::stock_style::COMPAT);
            CHECK(same(style.Colors[entry.index], style_colour_of(expected)));
        }
        // The roles that carry the editor's look, exactly as the theme file writes them.
        const theme_colours &roles = value.colours;
        CHECK(same(style.Colors[ImGuiCol_Text], style_colour_of(colour("#c9ced8"))));
        CHECK(same(style.Colors[ImGuiCol_WindowBg], style_colour_of(colour("#1d2026"))));
        // ImGui's hints (a shortcut, a placeholder) in the kit's hint colour, faint (3.16.12).
        CHECK(same(style.Colors[ImGuiCol_TextDisabled], style_colour_of(roles.faint)));
        // A stock popup and a tooltip on the kit's popup surface, a modal's dim the shade (3.16.12).
        CHECK(same(style.Colors[ImGuiCol_PopupBg], style_colour_of(colour("#24272d"))));
        CHECK(same(style.Colors[ImGuiCol_PopupBg], style_colour_of(tokens.colour(kit::colour_token::POPUP))));
        const theme_colour &shade = tokens.colour(kit::colour_token::SHADE);
        CHECK(same(style.Colors[ImGuiCol_ModalWindowDimBg], style_colour_of(shade)));
        // Structural lines and the dock splitters at rest are line2 (04b 3.16.3, phase 0 memo).
        CHECK(same(style.Colors[ImGuiCol_Border], style_colour_of(roles.line2)));
        CHECK(same(style.Colors[ImGuiCol_FrameBg], style_colour_of(roles.sunken)));
        CHECK(same(style.Colors[ImGuiCol_MenuBarBg], style_colour_of(roles.menu)));
        CHECK(same(style.Colors[ImGuiCol_TitleBg], style_colour_of(roles.tabbar)));
        CHECK(same(style.Colors[ImGuiCol_Button], style_colour_of(roles.control)));
        // Midnight's text reads on the whole mix towards the selection background.
        const theme_colour header = mix_theme_colours(roles.head, roles.accentSoft, 0.4f);
        CHECK(same(style.Colors[ImGuiCol_Header], style_colour_of(header)));
        const theme_colour pressed = mix_theme_colours(roles.control, roles.accentSoft, 0.75f);
        CHECK(same(style.Colors[ImGuiCol_ButtonActive], style_colour_of(pressed)));
        CHECK(same(style.Colors[ImGuiCol_CheckMark], style_colour_of(roles.accent)));
        CHECK(same(style.Colors[ImGuiCol_TabSelected], style_colour_of(roles.panel)));
        // The kit paints the tab overline itself (TabBarOverlineSize 0): ImGui's is transparent.
        CHECK(style.Colors[ImGuiCol_TabSelectedOverline].w == 0.0f);
        // The highlighted plot line, which stock code also draws warnings in: the error role.
        CHECK(same(style.Colors[ImGuiCol_PlotLinesHovered], style_colour_of(roles.error)));
        // Transparent where ImGui means "show what lies beneath".
        CHECK(style.Colors[ImGuiCol_ChildBg].w == 0.0f);
        CHECK(style.Colors[ImGuiCol_TableRowBg].w == 0.0f);
        CHECK(style.Colors[ImGuiCol_BorderShadow].w == 0.0f);
    }

    TEST_CASE("apply_theme_style - stock rows show their hover and press, stock hints are the kit's") {
        for (const theme &value : builtin_themes()) {
            CAPTURE(value.name);
            ImGuiStyle style = ImGuiStyle();
            apply_theme_style(value, style, kit::stock_style::COMPAT);
            const auto colour_of = [&style](ImGuiCol index) {
                const ImVec4 &colour = style.Colors[index];
                theme_colour converted = {};
                converted.r = static_cast<u8>(std::lround(colour.x * 255.0f));
                converted.g = static_cast<u8>(std::lround(colour.y * 255.0f));
                converted.b = static_cast<u8>(std::lround(colour.z * 255.0f));
                converted.a = static_cast<u8>(std::lround(colour.w * 255.0f));
                return converted;
            };
            const kit::token_set tokens = kit::make_token_set(value);
            CHECK(colour_of(ImGuiCol_TextDisabled) == tokens.colour(kit::colour_token::FAINT));
            // A selected Selectable or an open collapsing header at rest, and any row, tree node or menu item under
            // the pointer and pressed.
            const theme_colour rest = colour_of(ImGuiCol_Header);
            const theme_colour hovered = colour_of(ImGuiCol_HeaderHovered);
            const theme_colour held = colour_of(ImGuiCol_HeaderActive);
            CAPTURE(to_string(rest));
            CAPTURE(to_string(hovered));
            CAPTURE(to_string(held));
            CHECK(theme_colour_difference(rest, hovered) >= kit::MIN_STATE_STEP);
            CHECK(theme_colour_difference(hovered, held) >= kit::MIN_STATE_STEP);
            CHECK(theme_colour_difference(rest, held) >= kit::MIN_STATE_STEP);
        }
    }

    TEST_CASE("apply_theme_style - every built-in theme gives a different window colour") {
        std::vector<ImVec4> panels = {};
        for (const theme &value : builtin_themes()) {
            CAPTURE(value.name);
            ImGuiStyle style = ImGuiStyle();
            apply_theme_style(value, style, kit::stock_style::COMPAT);
            CHECK(same(style.Colors[ImGuiCol_WindowBg], style_colour_of(value.colours.panel)));
            for (const ImVec4 &other : panels) {
                CHECK_FALSE(same(other, style.Colors[ImGuiCol_WindowBg]));
            }
            panels.push_back(style.Colors[ImGuiCol_WindowBg]);
        }
    }

    TEST_CASE("apply_theme_style - density and rounding come from a fresh style and never compound") {
        const ImGuiStyle defaults = ImGuiStyle();
        theme value = builtin("Midnight");
        ImGuiStyle style = ImGuiStyle();

        SUBCASE("comfortable is ImGui's own spacing") {
            value.metrics.density = theme_density::COMFORTABLE;
            apply_theme_style(value, style, kit::stock_style::COMPAT);
            apply_theme_style(value, style, kit::stock_style::COMPAT);
            CHECK(same(style.WindowPadding, defaults.WindowPadding));
            CHECK(same(style.FramePadding, defaults.FramePadding));
            CHECK(same(style.ItemSpacing, defaults.ItemSpacing));
            CHECK(same(style.ItemInnerSpacing, defaults.ItemInnerSpacing));
            CHECK(same(style.CellPadding, defaults.CellPadding));
            CHECK(style.IndentSpacing == defaults.IndentSpacing);
            // The kit's 6 px scrollbar (04b 3.16.12).
            CHECK(style.ScrollbarSize == 6.0f);
        }
        SUBCASE("compact and spacious scale the paddings and spacings to whole pixels") {
            for (const theme_density density : {theme_density::COMPACT, theme_density::SPACIOUS}) {
                CAPTURE(to_string(density));
                value.metrics.density = density;
                const f32 factor = kit::density_factor(density);
                // Twice, after another density: nothing of the earlier application survives.
                apply_theme_style(value, style, kit::stock_style::COMPAT);
                apply_theme_style(value, style, kit::stock_style::COMPAT);
                CHECK(style.FramePadding.x == std::round(defaults.FramePadding.x * factor));
                CHECK(style.FramePadding.y == std::round(defaults.FramePadding.y * factor));
                CHECK(style.WindowPadding.x == std::round(defaults.WindowPadding.x * factor));
                CHECK(style.ItemSpacing.x == std::round(defaults.ItemSpacing.x * factor));
                CHECK(style.ItemSpacing.y == std::round(defaults.ItemSpacing.y * factor));
                CHECK(style.ItemInnerSpacing.y == std::round(defaults.ItemInnerSpacing.y * factor));
                CHECK(style.CellPadding.y == std::round(defaults.CellPadding.y * factor));
                CHECK(style.IndentSpacing == std::round(defaults.IndentSpacing * factor));
            }
            value.metrics.density = theme_density::COMFORTABLE;
            apply_theme_style(value, style, kit::stock_style::COMPAT);
            CHECK(same(style.FramePadding, defaults.FramePadding));
        }
        SUBCASE("the rounding goes to the window, child, popup, frame and grab; tabs are square") {
            value.metrics.rounding = 7.0f;
            apply_theme_style(value, style, kit::stock_style::COMPAT);
            for (const f32 rounding : {
              style.WindowRounding,
              style.ChildRounding,
              style.PopupRounding,
              style.FrameRounding,
              style.GrabRounding,
            }) {
                CHECK(rounding == doctest::Approx(7.0f));
            }
            // Square tabs and a fully rounded 6 px scrollbar (04b 3.16.8, 3.16.12), whatever the rounding.
            CHECK(style.TabRounding == 0.0f);
            CHECK(style.ScrollbarRounding == 3.0f);
            value.metrics.rounding = 0.0f;
            apply_theme_style(value, style, kit::stock_style::COMPAT);
            CHECK(style.FrameRounding == 0.0f);
            CHECK(style.TabRounding == 0.0f);
        }
        SUBCASE("a larger font scales every size once") {
            value.fonts.size = 26.0f;
            value.metrics.rounding = 4.0f;
            apply_theme_style(value, style, kit::stock_style::COMPAT);
            apply_theme_style(value, style, kit::stock_style::COMPAT);
            ImGuiStyle doubled = ImGuiStyle();
            doubled.ScaleAllSizes(2.0f);
            CHECK(same(style.FramePadding, doubled.FramePadding));
            CHECK(style.ScrollbarSize == 12.0f);
            CHECK(style.FrameRounding == doctest::Approx(8.0f));
            value.fonts.size = 13.0f;
            apply_theme_style(value, style, kit::stock_style::COMPAT);
            CHECK(same(style.FramePadding, defaults.FramePadding));
            CHECK(style.ScrollbarSize == 6.0f);
        }
    }

    TEST_CASE("apply_gizmo_style - the handles in the highlight's role, the labels in strong, the kit's axis colours") {
        const theme_colours &roles = builtin("Deep Ocean").colours;
        const ImGuizmo::Style defaults = ImGuizmo::Style();
        for (const auto &[highlight, role] : {
          std::pair<gizmo_highlight, theme_colour>{gizmo_highlight::ACCENT, roles.accent},
          std::pair<gizmo_highlight, theme_colour>{gizmo_highlight::PLAY, roles.play},
          std::pair<gizmo_highlight, theme_colour>{gizmo_highlight::PERSIST, roles.persist},
        }) {
            CAPTURE(static_cast<int>(highlight));
            apply_gizmo_style(roles, highlight);
            const ImGuizmo::Style &style = ImGuizmo::GetStyle();
            CHECK(same(style.Colors[ImGuizmo::SELECTION], style_colour_of(role)));
            CHECK(same(style.Colors[ImGuizmo::ROTATION_USING_BORDER], style_colour_of(role)));
            CHECK(style.Colors[ImGuizmo::ROTATION_USING_FILL].w == doctest::Approx(0.5f).epsilon(0.01));
            CHECK(same(style.Colors[ImGuizmo::TEXT], style_colour_of(roles.strong)));
            CHECK(same(style.Colors[ImGuizmo::TEXT_SHADOW], style_colour_of(roles.line2)));
            CHECK(same(style.Colors[ImGuizmo::SCALE_LINE], style_colour_of(roles.faint)));
            CHECK(same(style.Colors[ImGuizmo::DIRECTION_X], style_colour_of(kit::AXIS_X_COLOUR)));
            CHECK(same(style.Colors[ImGuizmo::DIRECTION_Y], style_colour_of(kit::AXIS_Y_COLOUR)));
            CHECK(same(style.Colors[ImGuizmo::DIRECTION_Z], style_colour_of(kit::AXIS_Z_COLOUR)));
            // The planes take the axis colour at ImGuizmo's own opacity.
            ImVec4 planeZ = style_colour_of(kit::AXIS_Z_COLOUR);
            planeZ.w = defaults.Colors[ImGuizmo::PLANE_Z].w;
            CHECK(same(style.Colors[ImGuizmo::PLANE_Z], planeZ));
        }
    }

    TEST_CASE("back_buffer_colour - the panel colour, display-referred, in 0 to 1") {
        const theme &value = builtin("Midnight");
        const math::vec4 cleared = back_buffer_colour(value);
        CHECK(cleared.x == doctest::Approx(static_cast<f32>(0x1d) / 255.0f));
        CHECK(cleared.y == doctest::Approx(static_cast<f32>(0x20) / 255.0f));
        CHECK(cleared.z == doctest::Approx(static_cast<f32>(0x26) / 255.0f));
        CHECK(cleared.w == doctest::Approx(1.0f));
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Fills and the play border

    /*===========================================================================*/
    /*===========================================================================*/
    // theme_applier

    TEST_CASE("theme_applier - shows the active theme, or the preview while there is one") {
        editor_test::headless_editor editor = {};
        theme_applier applier = {};
        CHECK(&applier.shown(editor.context()) == &editor.context().themes().active());
        CHECK_FALSE(applier.previewing());
        applier.set_preview(builtin("Synthwave"));
        CHECK(applier.previewing());
        CHECK(applier.shown(editor.context()).name == "Synthwave");
        applier.clear_preview();
        CHECK_FALSE(applier.previewing());
        CHECK(applier.shown(editor.context()).name == "Midnight");
        // Ending no preview changes nothing.
        applier.clear_preview();
        CHECK_FALSE(applier.previewing());
    }

    TEST_CASE("theme_applier - applies the style when the shown theme may have changed, and only then") {
        editor_test::headless_editor editor = {};
        theme_applier applier = {};
        // Without an ImGui context there is nothing to apply to.
        CHECK_FALSE(applier.apply_style(editor.context()));
        imgui_frame_scope scope{};
        CHECK(applier.apply_style(editor.context()));
        CHECK(same(ImGui::GetStyle().Colors[ImGuiCol_WindowBg], style_colour_of(builtin("Midnight").colours.panel)));
        // Without a kit context, the style a kit context would write: the canary on the stock-widget colours in a
        // Debug build (3.16.7), COMPAT in the others.
        const theme_colour button = kit::DEFAULT_STOCK_STYLE == kit::stock_style::CANARY ? kit::CANARY_COLOUR :
          builtin("Midnight").colours.control;
        CHECK(same(ImGui::GetStyle().Colors[ImGuiCol_Button], style_colour_of(button)));
        CHECK_FALSE(applier.apply_style(editor.context()));
        // A refresh request applies again, even inside a frame.
        scope.begin_frame();
        applier.request_refresh();
        CHECK(applier.apply_style(editor.context()));
        scope.end_frame();
        // A new library revision: another theme chosen.
        editor.context().user_settings().activeTheme = "Autumn";
        editor.context().sync_themes();
        CHECK(applier.apply_style(editor.context()));
        CHECK(same(ImGui::GetStyle().Colors[ImGuiCol_WindowBg], style_colour_of(builtin("Autumn").colours.panel)));
        // A preview set and ended.
        applier.set_preview(builtin("Aurora"));
        CHECK(applier.apply_style(editor.context()));
        CHECK(same(ImGui::GetStyle().Colors[ImGuiCol_Text], style_colour_of(builtin("Aurora").colours.text)));
        applier.clear_preview();
        CHECK(applier.apply_style(editor.context()));
        CHECK(same(ImGui::GetStyle().Colors[ImGuiCol_Text], style_colour_of(builtin("Autumn").colours.text)));
        CHECK_FALSE(applier.apply_style(editor.context()));
        CHECK(applier.style_applications() == 5);
        // ImGuizmo takes the theme as well.
        const ImVec4 &selection = ImGuizmo::GetStyle().Colors[ImGuizmo::SELECTION];
        CHECK(same(selection, style_colour_of(builtin("Autumn").colours.accent)));
    }

    TEST_CASE("theme_applier - another ImGui context gets the theme again") {
        editor_test::headless_editor editor = {};
        theme_applier applier = {};
        {
            imgui_frame_scope first{};
            CHECK(applier.apply_style(editor.context()));
            CHECK_FALSE(applier.apply_style(editor.context()));
        }
        // The first context is gone (its shutdown hook told the applier); a new one starts with ImGui's own style.
        imgui_frame_scope second{};
        const ImVec4 midnight = style_colour_of(builtin("Midnight").colours.panel);
        CHECK_FALSE(same(ImGui::GetStyle().Colors[ImGuiCol_WindowBg], midnight));
        CHECK(applier.apply_style(editor.context()));
        CHECK(same(ImGui::GetStyle().Colors[ImGuiCol_WindowBg], style_colour_of(builtin("Midnight").colours.panel)));
        applier.release();
        CHECK(applier.apply_style(editor.context()));
    }

    TEST_CASE("theme_applier - fonts load outside a frame, only when they changed, with one warning per load") {
        editor_test::headless_editor editor = {};
        testing::temp_directory directory = {};
        theme_applier applier = {};
        applier.set_font_folders({directory.path() / "fonts"});
        CHECK(applier.font_folders(editor.context()).size() == 1);
        imgui_frame_scope scope{};
        editor.log().clear();
        REQUIRE(applier.fonts_due(editor.context()));
        CHECK(applier.load_fonts(editor.context()));
        CHECK(applier.font_loads() == 1);
        CHECK(applier.loaded_fonts().ui.empty());
        CHECK(editor.log().count(core::log_level::WARN) == 1);
        // Nothing changed: no second load, no second warning, and no load at all inside a frame.
        CHECK_FALSE(applier.fonts_due(editor.context()));
        CHECK_FALSE(applier.load_fonts(editor.context()));
        applier.reload_fonts();
        scope.begin_frame();
        CHECK_FALSE(applier.fonts_due(editor.context()));
        CHECK_FALSE(applier.load_fonts(editor.context()));
        scope.end_frame();
        CHECK(editor.log().count(core::log_level::WARN) == 1);
        // A font installed and reloaded: the monospace font has its own file now (Inter with the weights the kit's
        // roles use, so no weight falls back).
        for (const std::string_view weight : {"Regular", "Medium", "SemiBold"}) {
            editor_test::write_test_font(directory.path() / "fonts" / ("Inter-" + std::string(weight) + ".ttf"));
        }
        editor_test::write_test_font(directory.path() / "fonts" / "FiraCode-Regular.ttf");
        CHECK(applier.load_fonts(editor.context()));
        CHECK(applier.loaded_fonts().ui == "Inter");
        CHECK(applier.loaded_fonts().mono == "Fira Code");
        CHECK(editor_test::mono_font() != nullptr);
        CHECK(editor.log().count(core::log_level::WARN) == 1);
        // A preview with another size loads again, at that size.
        theme larger = builtin("Midnight");
        larger.fonts.size = 18.0f;
        applier.set_preview(larger);
        CHECK(applier.load_fonts(editor.context()));
        CHECK(ImGui::GetIO().Fonts->Fonts[0]->FontSize == doctest::Approx(18.0f));
        CHECK(applier.font_loads() == 3);
        // The default folders: the user configuration folder's, then the executable's.
        applier.set_font_folders({});
        const std::vector<std::filesystem::path> folders = applier.font_folders(editor.context());
        REQUIRE(folders.size() == 2);
        CHECK(folders[0] == editor.user_config_directory() / "fonts");
        CHECK(folders[1].filename() == "fonts");
    }

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    TEST_CASE("theme_applier - the renderer clears the back buffer to the panel colour") {
        editor_test::picture_editor editor = {};
        editor.use_window_renderer(true);
        imgui_frame_scope scope{};
        theme_applier applier = {};
        CHECK(applier.apply_style(editor.context()));
        const std::optional<math::vec4> cleared = editor.window_renderer().back_buffer_clear();
        REQUIRE(cleared.has_value());
        const math::vec4 panel = back_buffer_colour(editor.context().themes().active());
        CHECK(cleared->x == doctest::Approx(panel.x));
        CHECK(cleared->y == doctest::Approx(panel.y));
        CHECK(cleared->z == doctest::Approx(panel.z));
        CHECK(cleared->w == doctest::Approx(1.0f));
        // The null device clears its (null) back buffer with it.
        editor.end_frame();
        CHECK(editor.window_renderer().stats().backBufferCleared);
        // A preview's panel colour replaces it.
        applier.set_preview(builtin("High contrast"));
        CHECK(applier.apply_style(editor.context()));
        const math::vec4 contrast = back_buffer_colour(builtin("High contrast"));
        CHECK(editor.window_renderer().back_buffer_clear()->x == doctest::Approx(contrast.x));
        CHECK(editor.window_renderer().back_buffer_clear()->z == doctest::Approx(contrast.z));
    }

    TEST_CASE("theme_applier - every font load tells the renderer's ImGui backend to upload the rebuilt atlas") {
        editor_test::picture_editor editor = {};
        editor.use_window_renderer(true);
        testing::temp_directory directory = {};
        imgui_frame_scope scope{};
        theme_applier applier = {};
        applier.set_font_folders({directory.path() / "fonts"});
        renderer::imgui_renderer *backend = editor.window_renderer().imgui();
        REQUIRE(backend != nullptr);
        const u64 before = backend->font_atlas_invalidations();
        CHECK(applier.load_fonts(editor.context()));
        CHECK(backend->font_atlas_invalidations() == before + 1);
        // Nothing changed: no load, so no upload is asked for.
        CHECK_FALSE(applier.load_fonts(editor.context()));
        CHECK(backend->font_atlas_invalidations() == before + 1);
        // Reload fonts rebuilds an atlas of the same size, which may land at the same address: told again.
        applier.reload_fonts();
        CHECK(applier.load_fonts(editor.context()));
        CHECK(backend->font_atlas_invalidations() == before + 2);
        // A preview with other fonts as well.
        theme larger = builtin("Midnight");
        larger.name = "Larger";
        larger.fonts.size = 16.0f;
        applier.set_preview(larger);
        CHECK(applier.load_fonts(editor.context()));
        CHECK(backend->font_atlas_invalidations() == before + 3);
    }

    TEST_CASE("theme_applier - upload_glyphs tells the renderer when texts added glyphs, once for each change") {
        // This starts an editor of its own, so it comes before the one below.
        const std::filesystem::path fonts = editor_test::bundled_font_folder();
        editor_test::picture_editor editor = {};
        editor.use_window_renderer(true);
        imgui_frame_scope scope{};
        kit::kit_context kit = {};
        theme_applier applier = {};
        applier.set_font_folders({fonts});
        applier.attach_kit(&kit);
        renderer::imgui_renderer *backend = editor.window_renderer().imgui();
        REQUIRE(backend != nullptr);
        // Before the fonts are loaded there is nothing to do.
        applier.ready_glyphs(editor.context());
        CHECK_FALSE(applier.upload_glyphs(editor.context()));
        CHECK(applier.load_fonts(editor.context()));
        const u64 before = backend->font_atlas_invalidations();
        CHECK_FALSE(applier.upload_glyphs(editor.context()));
        (void) kit.type().measure(kit::type_role::BODY, "plain \u00E9 text");
        CHECK_FALSE(applier.upload_glyphs(editor.context()));
        CHECK(backend->font_atlas_invalidations() == before);
        (void) kit.type().measure(kit::type_role::BODY, "\u0141\u00F3d\u017A");
        CHECK(applier.upload_glyphs(editor.context()));
        CHECK(backend->font_atlas_invalidations() == before + 1);
        (void) kit.type().measure(kit::type_role::BODY, "\u0141\u00F3d\u017A");
        CHECK_FALSE(applier.upload_glyphs(editor.context()));
        CHECK(backend->font_atlas_invalidations() == before + 1);
        // A rebuild tells it itself.
        applier.reload_fonts();
        CHECK(applier.load_fonts(editor.context()));
        CHECK(backend->font_atlas_invalidations() == before + 2);
        CHECK_FALSE(applier.upload_glyphs(editor.context()));
    }

    TEST_CASE("editor_max_texture_size - the largest texture the renderer's device takes") {
        editor_test::picture_editor editor = {};
        const rhi::device *device = editor.context().engine_context().device;
        REQUIRE(device != nullptr);
        CHECK(editor_max_texture_size(editor.context()) == device->capabilities().maxTextureDimension2d);
        theme_applier applier = {};
        CHECK(applier.font_texture_limit(editor.context()) == device->capabilities().maxTextureDimension2d);
    }

    TEST_CASE("theme_applier - a GPU at Vulkan's 4096 minimum gets a font atlas that fits it") {
        // The null device stands in for that GPU (device_desc::nullMaxTextureDimension2d): its limit, not the RHI's
        // 16384 default, must reach the typography. Kit scale 5.3 at density 2 from the bundled fonts needs a texture
        // taller than 4096 with every code ligature (4543 rows), so the limit shows in the atlas as well as in the
        // report. The largest type, kit scale 6, needs it without them too (test_typography.cpp).
        const std::filesystem::path bundled = editor_test::bundled_font_folder();
        rhi::device_desc desc = {};
        desc.backend = rhi::graphics_backend::NULL_DEVICE;
        desc.nullMaxTextureDimension2d = 4096;
        core::result<std::unique_ptr<rhi::device>> created = rhi::device::create(desc);
        CONJURE_REQUIRE_OK(created);
        const std::unique_ptr<rhi::device> smaller = std::move(created).value();
        REQUIRE(smaller->capabilities().maxTextureDimension2d == 4096);

        editor_test::headless_editor editor = {};
        engine::engine_context &engineContext = editor.context().engine_context();
        rhi::device *engineDevice = engineContext.device;
        engineContext.device = smaller.get();
        CHECK(editor_max_texture_size(editor.context()) == 4096);
        theme_applier applier = {};
        CHECK(applier.font_texture_limit(editor.context()) == 4096);

        platform::null_backend *window = engineContext.window->as_null();
        REQUIRE(window != nullptr);
        window->simulate_content_scale(math::vec2(2.0f));
        REQUIRE(editor_rasterizer_density(editor.context()) == doctest::Approx(2.0f));
        applier.set_font_folders({bundled});
        theme large = builtin("Midnight");
        large.fonts.size = 23.0f;
        applier.set_preview(large);
        editor.context().user_settings().uiScale = 300;
        {
            imgui_frame_scope scope{};
            CHECK(applier.load_fonts(editor.context()));
            const kit::typography &type = applier.typography();
            CHECK(type.scale() == kit::kit_scale(large.fonts.size, 3.0f));
            CHECK(type.report().maxTextureSize == 4096);
            CHECK(type.report().rasterizerDensity == doctest::Approx(2.0f));
            CHECK_FALSE(type.report().fellBack);
            CHECK(type.report().textureSize.x <= 4096);
            CHECK(type.report().textureSize.y <= 4096);
            const ImFontAtlas &atlas = *ImGui::GetIO().Fonts;
            CHECK(atlas.TexWidth <= 4096);
            CHECK(atlas.TexHeight <= 4096);
            // The code ligatures gave way first (MONO keeps its alternates, LOG loses them), so the text stays sharp.
            CHECK(type.shapes(kit::type_role::MONO));
            CHECK_FALSE(type.shapes(kit::type_role::LOG));

            // Back on the RHI's default limit the atlas may grow again: the fonts are due.
            engineContext.device = engineDevice;
            CHECK(applier.font_texture_limit(editor.context()) == editor_max_texture_size(editor.context()));
            CHECK(applier.fonts_due(editor.context()) == (editor_max_texture_size(editor.context()) != 4096));
        }
        window->simulate_content_scale(math::vec2(1.0f));
        editor.context().user_settings().uiScale = DEFAULT_UI_SCALE;
    }
#endif
    /*-------------------------------------------------------------------*/
    // The typography's scheduling (docs/design/04b_editor_widget_kit.md 3.16.2)

    TEST_CASE("editor_ui_scale_for - the user's uiScale times the OS scale over the framebuffer scale") {
        // A Windows or X11 display at 150 %: the OS scale is 1.5 and the framebuffer as large as the window, so the
        // sizes grow by half.
        CHECK(editor_ui_scale_for(DEFAULT_UI_SCALE, 1.5f, 1.0f) == doctest::Approx(1.5f));
        CHECK(editor_ui_scale_for(125, 1.5f, 1.0f) == doctest::Approx(1.875f));
        // A Retina screen or a scaled Wayland output: the OS scale is the framebuffer's, so the layout keeps its size
        // and the glyphs are rasterised finer.
        CHECK(editor_ui_scale_for(DEFAULT_UI_SCALE, 2.0f, 2.0f) == doctest::Approx(1.0f));
        CHECK(editor_ui_scale_for(150, 2.0f, 2.0f) == doctest::Approx(1.5f));
        // A plain 100 % display.
        CHECK(editor_ui_scale_for(DEFAULT_UI_SCALE, 1.0f, 1.0f) == doctest::Approx(1.0f));
        // The percent is clamped to the range a file may hold.
        CHECK(editor_ui_scale_for(1000, 1.0f, 1.0f) == doctest::Approx(static_cast<f32>(MAX_UI_SCALE) / 100.0f));
        CHECK(editor_ui_scale_for(0, 1.0f, 1.0f) == doctest::Approx(static_cast<f32>(MIN_UI_SCALE) / 100.0f));
        // A scale or density that is not a positive finite number counts as 1.
        const f32 infinite = std::numeric_limits<f32>::infinity();
        const f32 notANumber = std::numeric_limits<f32>::quiet_NaN();
        CHECK(editor_ui_scale_for(DEFAULT_UI_SCALE, 0.0f, 1.0f) == doctest::Approx(1.0f));
        CHECK(editor_ui_scale_for(DEFAULT_UI_SCALE, -1.5f, 1.0f) == doctest::Approx(1.0f));
        CHECK(editor_ui_scale_for(DEFAULT_UI_SCALE, notANumber, 1.0f) == doctest::Approx(1.0f));
        CHECK(editor_ui_scale_for(DEFAULT_UI_SCALE, 1.5f, 0.0f) == doctest::Approx(1.5f));
        CHECK(editor_ui_scale_for(DEFAULT_UI_SCALE, 1.5f, infinite) == doctest::Approx(1.5f));
    }

    TEST_CASE("regression - code sweep F015 the kit follows a monitor at 150 % whose framebuffer is the window's") {
        // Main's F015 made window::content_scale() the framebuffer to window ratio, 1 on Windows and X11 at any DPI.
        // The UI scale took the OS scale from it, so a 150 % display drew the kit at 100 %: it reads the monitor's.
        editor_test::headless_editor editor = {};
        REQUIRE(editor.is_initialised());
        platform::null_backend *window = editor.context().engine_context().window->as_null();
        REQUIRE(window != nullptr);
        window->simulate_monitor_scale(math::vec2(1.5f));
        CHECK(window->content_scale() == math::vec2(1.0f));
        CHECK(editor_rasterizer_density(editor.context()) == doctest::Approx(1.0f));
        CHECK(editor_ui_scale(editor.context()) == doctest::Approx(1.5f));
        editor.context().user_settings().uiScale = 200;
        CHECK(editor_ui_scale(editor.context()) == doctest::Approx(3.0f));
        editor.context().user_settings().uiScale = DEFAULT_UI_SCALE;
        window->simulate_monitor_scale(math::vec2(1.0f));
        CHECK(editor_ui_scale(editor.context()) == doctest::Approx(1.0f));
    }

    TEST_CASE("editor_ui_scale - the user's uiScale times the monitor's OS scale over the framebuffer scale") {
        editor_test::headless_editor editor = {};
        REQUIRE(editor.is_initialised());
        CHECK(editor_ui_scale(editor.context()) == doctest::Approx(1.0f));
        CHECK(editor_rasterizer_density(editor.context()) == doctest::Approx(1.0f));
        editor.context().user_settings().uiScale = 150;
        CHECK(editor_ui_scale(editor.context()) == doctest::Approx(1.5f));
        // A value outside the range a file may hold is clamped.
        editor.context().user_settings().uiScale = 1000;
        CHECK(editor_ui_scale(editor.context()) == doctest::Approx(static_cast<f32>(MAX_UI_SCALE) / 100.0f));
        editor.context().user_settings().uiScale = DEFAULT_UI_SCALE;

        // The null window scales its framebuffer and its monitor's OS scale together (simulate_content_scale), as a
        // Retina screen does: the layout keeps its size and the glyphs are rasterised finer.
        platform::null_backend *window = editor.context().engine_context().window->as_null();
        REQUIRE(window != nullptr);
        REQUIRE(window->window_size().x > 0);
        window->simulate_content_scale(math::vec2(2.0f));
        REQUIRE(window->monitors().size() == 1);
        CHECK(window->monitors()[0].contentScale.y == doctest::Approx(2.0f));
        CHECK(editor_rasterizer_density(editor.context()) == doctest::Approx(2.0f));
        CHECK(editor_ui_scale(editor.context()) == doctest::Approx(1.0f));
        editor.context().user_settings().uiScale = 125;
        CHECK(editor_ui_scale(editor.context()) == doctest::Approx(1.25f));
    }

    TEST_CASE("editor_max_texture_size - 16384 without a device, the RHI's default") {
        editor_test::headless_editor editor = {};
        REQUIRE(editor.is_initialised());
        engine::engine_context &engineContext = editor.context().engine_context();
        rhi::device *device = engineContext.device;
        engineContext.device = nullptr;
        CHECK(editor_max_texture_size(editor.context()) == 16384);
        CHECK(editor_max_texture_size(editor.context()) == kit::DEFAULT_MAX_TEXTURE_SIZE);
        engineContext.device = device;
    }

    TEST_CASE("theme_applier - the fonts fit the texture limit, and a new limit or cap loads them again") {
        // Kit scale 5.3 from the bundled fonts: 2048 x 4096 with every code ligature (2394 rows), 2048 x 2048 without
        // them (1808), which the largest type, kit scale 6, passes with its twelve roles (test_typography.cpp). The
        // bundled folder is found through an editor of its own, before this one exists (one window per process).
        const std::filesystem::path bundled = editor_test::bundled_font_folder();
        editor_test::headless_editor editor = {};
        theme_applier applier = {};
        applier.set_font_folders({bundled});
        theme large = builtin("Midnight");
        large.fonts.size = 23.0f;
        applier.set_preview(large);
        editor.context().user_settings().uiScale = 300;
        imgui_frame_scope scope{};
        editor.log().clear();
        const u32 deviceLimit = editor_max_texture_size(editor.context());
        CHECK(applier.font_texture_cap() == 0);
        CHECK(applier.font_texture_limit(editor.context()) == deviceLimit);
        CHECK(applier.load_fonts(editor.context()));
        kit::typography &type = applier.typography();
        CHECK(type.scale() == kit::kit_scale(large.fonts.size, 3.0f));
        CHECK(type.report().maxTextureSize == deviceLimit);
        CHECK(type.report().textureSize == math::uvec2(2048, 4096));
        CHECK(type.shapes(kit::type_role::LOG));
        CHECK_FALSE(applier.fonts_due(editor.context()));

        // A cap below: the fonts load again, inside it, the code ligatures giving way.
        applier.set_font_texture_cap(2048);
        CHECK(applier.font_texture_cap() == 2048);
        CHECK(applier.font_texture_limit(editor.context()) == 2048);
        CHECK(applier.fonts_due(editor.context()));
        CHECK(applier.load_fonts(editor.context()));
        CHECK(applier.font_loads() == 2);
        CHECK(type.report().maxTextureSize == 2048);
        CHECK(type.report().textureSize == math::uvec2(2048, 2048));
        CHECK_FALSE(type.shapes(kit::type_role::LOG));
        CHECK(type.built());
        CHECK_FALSE(applier.fonts_due(editor.context()));
        CHECK(editor.log().count(core::log_level::WARN) == 1);
        CHECK(editor.log().contains(core::log_level::WARN, "past the GPU's limit of 2048 a side"));

        // A cap above the GPU's own limit never raises it: the device's limit again, and the ligatures with it.
        applier.set_font_texture_cap(deviceLimit * 2);
        CHECK(applier.font_texture_limit(editor.context()) == deviceLimit);
        CHECK(applier.fonts_due(editor.context()));
        CHECK(applier.load_fonts(editor.context()));
        CHECK(type.report().maxTextureSize == deviceLimit);
        CHECK(type.shapes(kit::type_role::LOG));
        // No cap is the same limit: nothing to load.
        applier.set_font_texture_cap(0);
        CHECK_FALSE(applier.fonts_due(editor.context()));
        CHECK(applier.font_loads() == 3);
        editor.context().user_settings().uiScale = DEFAULT_UI_SCALE;
    }

    TEST_CASE("theme_applier - the typography rebakes when the UI scale changes") {
        editor_test::headless_editor editor = {};
        testing::temp_directory directory = {};
        const std::filesystem::path fonts = directory.path() / "fonts";
        for (const std::string_view weight : {"Regular", "Medium", "SemiBold"}) {
            editor_test::write_test_font(fonts / ("Inter-" + std::string(weight) + ".ttf"));
        }
        editor_test::write_test_font(fonts / "FiraCode-Regular.ttf");
        theme_applier applier = {};
        applier.set_font_folders({fonts});
        imgui_frame_scope scope{};
        editor.log().clear();
        CHECK(applier.load_fonts(editor.context()));
        CHECK(applier.typography().scale() == doctest::Approx(1.0f));
        CHECK(applier.typography().built());
        CHECK_FALSE(applier.fonts_due(editor.context()));
        editor.context().user_settings().uiScale = 150;
        CHECK(applier.fonts_due(editor.context()));
        CHECK(applier.load_fonts(editor.context()));
        CHECK(applier.font_loads() == 2);
        CHECK(applier.typography().scale() == doctest::Approx(1.5f));
        CHECK(applier.typography().line_height(kit::type_role::CAPTION) == doctest::Approx(24.0f));
        // The editor's own UI font keeps the theme's size.
        CHECK(ImGui::GetIO().Fonts->Fonts[0]->FontSize == doctest::Approx(13.0f));
        CHECK_FALSE(applier.fonts_due(editor.context()));
        CHECK(editor.log().count(core::log_level::WARN) == 0);
    }

    TEST_CASE("theme_applier - passes the codeLigatures setting to the typography without rebaking") {
        editor_test::headless_editor editor = {};
        testing::temp_directory directory = {};
        theme_applier applier = {};
        applier.set_font_folders({directory.path() / "fonts"});
        imgui_frame_scope scope{};
        editor.log().clear();
        CHECK(applier.load_fonts(editor.context()));
        CHECK(applier.typography().code_ligatures());
        editor.context().user_settings().codeLigatures = false;
        (void) applier.apply_style(editor.context());
        CHECK_FALSE(applier.typography().code_ligatures());
        CHECK_FALSE(applier.fonts_due(editor.context()));
        editor.context().user_settings().codeLigatures = true;
        (void) applier.apply_style(editor.context());
        CHECK(applier.typography().code_ligatures());
        CHECK(applier.font_loads() == 1);
    }

    TEST_CASE("theme_applier - bakes into the set typography, else the attached kit context's, else its own") {
        editor_test::headless_editor editor = {};
        testing::temp_directory directory = {};
        theme_applier applier = {};
        applier.set_font_folders({directory.path() / "fonts"});
        imgui_frame_scope scope{};
        editor.log().clear();
        kit::typography &own = applier.typography();
        CHECK(applier.load_fonts(editor.context()));
        CHECK(own.builds() == 1);

        kit::kit_context kit = {};
        applier.attach_kit(&kit);
        CHECK(&applier.typography() == &kit.type());
        CHECK(applier.fonts_due(editor.context()));
        CHECK(applier.load_fonts(editor.context()));
        CHECK(kit.type().builds() == 1);
        CHECK(kit.type().built());
        CHECK_FALSE(own.built());

        kit::typography chosen = {};
        applier.set_typography(&chosen);
        CHECK(&applier.typography() == &chosen);
        CHECK(applier.load_fonts(editor.context()));
        CHECK(chosen.builds() == 1);
        applier.set_typography(nullptr);
        CHECK(&applier.typography() == &kit.type());
        CHECK(applier.load_fonts(editor.context()));
        CHECK(kit.type().builds() == 2);
        applier.attach_kit(nullptr);
        CHECK(&applier.typography() == &own);
    }

    TEST_CASE("theme_applier - an ImGui context that shuts down takes the typography's fonts with it") {
        editor_test::headless_editor editor = {};
        testing::temp_directory directory = {};
        // A code font of its own, so the typography holds ligature rules the shutdown must drop too.
        const std::filesystem::path fonts = directory.path() / "fonts";
        for (const std::string_view weight : {"Regular", "Medium", "SemiBold"}) {
            editor_test::write_test_font(fonts / ("Inter-" + std::string(weight) + ".ttf"));
        }
        editor_test::write_bytes(fonts / "FiraCode-Regular.ttf", testing::make_ligature_font());
        kit::kit_context kit = {};
        theme_applier applier = {};
        applier.set_font_folders({fonts});
        editor.log().clear();

        // The applier's own typography, then the attached kit context's: the hook releases whichever it baked into.
        for (const bool attached : {false, true}) {
            CAPTURE(attached);
            applier.attach_kit(attached ? &kit : nullptr);
            kit::typography &type = applier.typography();
            {
                imgui_frame_scope scope{};
                CHECK(applier.load_fonts(editor.context()));
                CHECK(type.built());
                REQUIRE(type.line_height(kit::type_role::BODY) > 0.0f);
                REQUIRE(type.ligatures() != nullptr);
            }
            // Only release() empties the roles and the rules: line_height() reads the roles without the atlas check
            // font() and built() make, which no context being current already fails.
            CHECK(type.builds() == 1);
            CHECK(type.line_height(kit::type_role::BODY) == 0.0f);
            CHECK(type.ligatures() == nullptr);
            CHECK(type.font(kit::type_role::BODY) == nullptr);
            imgui_frame_scope again{};
            CHECK_FALSE(type.built());
            CHECK(applier.fonts_due(editor.context()));
            CHECK(applier.load_fonts(editor.context()));
            CHECK(type.built());
        }
        applier.attach_kit(nullptr);
    }

    TEST_CASE("theme_applier - a UI scale change applies the kit's tokens again, and the typography follows") {
        editor_test::headless_editor editor = {};
        testing::temp_directory directory = {};
        const std::filesystem::path fonts = directory.path() / "fonts";
        for (const std::string_view weight : {"Regular", "Medium", "SemiBold"}) {
            editor_test::write_test_font(fonts / ("Inter-" + std::string(weight) + ".ttf"));
        }
        editor_test::write_test_font(fonts / "FiraCode-Regular.ttf");
        kit::kit_context kit = {};
        theme_applier applier = {};
        applier.attach_kit(&kit);
        applier.set_font_folders({fonts});
        imgui_frame_scope scope{};
        editor.log().clear();
        CHECK(applier.apply_style(editor.context()));
        CHECK(applier.load_fonts(editor.context()));
        CHECK(kit.ui_scale() == 1.0f);
        CHECK(kit.tokens().scale == applier.typography().scale());
        CHECK_FALSE(applier.apply_style(editor.context()));
        const u32 applications = applier.style_applications();

        // The uiScale setting changes without a theme change: the next frame applies the tokens again before anything
        // draws, and the fonts follow at its end.
        const auto check_scale = [&](f32 expected) {
            CAPTURE(expected);
            scope.begin_frame();
            CHECK(applier.apply_style(editor.context()));
            scope.end_frame();
            CHECK(kit.ui_scale() == doctest::Approx(expected));
            CHECK(kit.tokens().scale == doctest::Approx(expected));
            CHECK(kit.tokens().px(kit::metric::TOOLBAR) == std::round(40.0f * expected));
            CHECK_FALSE(applier.apply_style(editor.context()));
            CHECK(applier.fonts_due(editor.context()));
            CHECK(applier.load_fonts(editor.context()));
            CHECK(applier.typography().scale() == kit.tokens().scale);
            // The global style and the editor's own fonts, for the panels not migrated yet, keep the theme's size.
            CHECK(ImGui::GetStyle().FramePadding.x == ImGuiStyle().FramePadding.x);
            CHECK(ImGui::GetStyle().WindowPadding.x == ImGuiStyle().WindowPadding.x);
            CHECK(ImGui::GetIO().Fonts->Fonts[0]->FontSize == doctest::Approx(13.0f));
        };
        editor.context().user_settings().uiScale = 150;
        check_scale(1.5f);
        editor.context().user_settings().uiScale = DEFAULT_UI_SCALE;
        check_scale(1.0f);
        // Settings replaced as a whole (a settings file read again) bring no theme change either.
        editor_user_settings settings = editor.context().user_settings();
        settings.uiScale = 200;
        editor.context().set_user_settings(settings);
        check_scale(2.0f);
        CHECK(applier.style_applications() == applications + 3);

        // A finer framebuffer with the content scale (a Retina screen) leaves the UI scale alone: the style is not
        // applied again, and the glyphs are rasterised finer.
        platform::null_backend *window = editor.context().engine_context().window->as_null();
        REQUIRE(window != nullptr);
        window->simulate_content_scale(math::vec2(2.0f));
        CHECK(editor_ui_scale(editor.context()) == doctest::Approx(2.0f));
        CHECK_FALSE(applier.apply_style(editor.context()));
        CHECK(applier.load_fonts(editor.context()));
        CHECK(applier.typography().report().rasterizerDensity == doctest::Approx(2.0f));
        CHECK(applier.typography().scale() == kit.tokens().scale);
        CHECK(editor.log().count(core::log_level::WARN) == 0);
        applier.attach_kit(nullptr);
    }
}
