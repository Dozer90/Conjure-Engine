#include "conjure/testing/doctest.h"

#include "conjure/testing/assert_capture.h"
#include "conjure/testing/log_capture.h"

#include "kit/support/kit_test_support.h"

#include "editor/kit/edit_session.h"

#include "conjure/core/log.h"
#include "conjure/core/math.h"
#include "conjure/core/platform_detect.h"
#include "conjure/core/types.h"
#include "conjure/editor/kit/controls.h"
#include "conjure/editor/kit/kit_context.h"
#include "conjure/editor/kit/paint.h"
#include "conjure/editor/kit/popups.h"
#include "conjure/editor/kit/widget.h"
#include "conjure/editor/theme.h"
#include "conjure/editor/ui/imgui_frame_scope.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <array>
#include <cmath>
#include <ranges>
#include <set>
#include <string>
#include <string_view>

// kit_context.h (docs/design/04b_editor_widget_kit.md 3.16.1, 3.16.7): the context, the stock colour table with the
// phase 0 corrections, the canary and its count, the current context, and the shared edit session.

using namespace conjure;
using namespace conjure::editor;
using namespace conjure::editor::kit;

namespace {
    /// <summary>
    /// The names of every built-in theme in builtin_themes()' order: the sweeps run the nine added themes as they do
    /// the six originals (editor UX round 2, OWNER ADDENDUM: more built-in themes).
    /// </summary>
    [[nodiscard]] auto theme_names() {
        return conjure::editor::builtin_themes() |
          std::views::transform([](const conjure::editor::theme &entry) { return std::string_view(entry.name); });
    }

    [[nodiscard]] theme_colour to_colour(const ImVec4 &value) noexcept {
        const auto channel = [](f32 component) noexcept {
            return static_cast<u8>(std::lround(component * 255.0f));
        };
        return theme_colour{channel(value.x), channel(value.y), channel(value.z), channel(value.w)};
    }

    [[nodiscard]] const stock_colour &row(ImGuiCol index) {
        return stock_colours()[static_cast<usize>(index)];
    }

    /// <summary>
    /// A kit-painted text field built on the shared edit session as the phase 0 memo's prototype is: painted until a
    /// click on it starts an edit, then TempInputText over the same rectangle.
    /// </summary>
    edit_result test_field(kit_context &kit, std::string_view key, std::string &value, const rect &bounds) {
        const std::string label = "##" + std::string(key);
        widget_options options = {};
        options.kind = widget_kind::TEXT_FIELD;
        options.interactive = false;
        const widget_scope scope(label, bounds, options);
        edit_session &session = kit.edits();
        edit_result result = {};
        (void) session.collect(scope.id(), value, result);
        bool active = ImGui::TempInputIsActive(scope.id());
        if (!active && scope.hovered() && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
            session.begin(scope.id(), value);
            result.started = true;
            active = true;
        }
        if (!active) {
            return result;
        }
        const edit_result step = session.edit(bounds, scope.id(), label.c_str(), 0, nullptr, math::vec2(6.0f, 3.0f),
          value);
        result.changed = step.changed;
        result.committed = result.committed || step.committed;
        result.cancelled = result.cancelled || step.cancelled;
        return result;
    }

    void type_text(const char *text) {
        ImGui::GetIO().AddInputCharactersUTF8(text);
    }

    void key(ImGuiKey which, bool down) {
        ImGui::GetIO().AddKeyEvent(which, down);
    }
}

TEST_SUITE("editor/kit/kit_context") {
    TEST_CASE("kit_context - starts with Midnight's tokens, the built-in icons, and Debug's canary, globally too "
      "[kit_conformance]") {
        kit_context kit;
        CHECK(kit.tokens() == make_token_set(kit_test::builtin("Midnight")));
        CHECK_FALSE(kit.applied_theme().has_value());
        CHECK(kit.ui_scale() == 1.0f);
        CHECK(kit.icons().size() == builtin_icon_names().size());
        // Every surface draws with the kit: in Debug builds the global style is the canary (3.16.7).
        CHECK(kit.stock() == DEFAULT_STOCK_STYLE);
        CHECK(DEFAULT_STOCK_STYLE == (CONJURE_DEBUG != 0 ? stock_style::CANARY : stock_style::COMPAT));
        CHECK(kit.canary_enabled() == (CONJURE_DEBUG != 0));
        CHECK(kit.frame() == 0);
        CHECK(kit.canary_warnings() == 0);
        CHECK(kit.edits().owner() == 0);
    }

    TEST_CASE("regression - phase4b rules-1 in a Debug build a stock widget anywhere shows the canary "
      "[kit_conformance]") {
        // The global style stayed COMPAT after every surface migrated: a stock widget outside a canary scope drew in
        // the kit's look, and the sweeps' canary checks of the surfaces without a scope could not fail.
        // Release-like builds compile the body out (an early return there is unreachable code, C4702 as an error).
        if constexpr (CONJURE_DEBUG != 0) {
            testing::log_capture log;
            ui::imgui_frame_scope scope;
            kit_context kit;
            const current_kit_scope current(kit);
            kit.set_canary_enabled(true);
            kit.apply_theme(kit_test::builtin("Midnight"));
            REQUIRE(kit.stock() == stock_style::CANARY);
            scope.begin_frame();
            kit.begin_frame();
            ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
            ImGui::SetNextWindowSize(ImVec2(300.0f, 200.0f));
            ImGui::Begin("Plain", nullptr, ImGuiWindowFlags_NoDecoration);
            (void) ImGui::Button("Stock");
            ImGui::End();
            const canary_report report = kit.end_frame();
            scope.end_frame();
            CHECK(report.vertices > 0);
        }
    }

    TEST_CASE("current - set_current, current_kit_scope and a destroyed context") {
        CHECK(current() == nullptr);
        kit_context outer;
        {
            const current_kit_scope scope(outer);
            CHECK(current() == &outer);
            kit_context inner;
            {
                const current_kit_scope nested(inner);
                CHECK(current() == &inner);
            }
            CHECK(current() == &outer);
        }
        CHECK(current() == nullptr);
        {
            kit_context temporary;
            set_current(&temporary);
            CHECK(current() == &temporary);
        }
        // A context destroyed while current is no longer current.
        CHECK(current() == nullptr);
        set_current(nullptr);
    }

    TEST_CASE("kit_context - apply_theme resolves the tokens, and the ImGui style when a context exists") {
        kit_context kit;
        const theme &autumn = kit_test::builtin("Autumn");
        kit.apply_theme(autumn, 1.5f);
        CHECK(kit.tokens() == make_token_set(autumn, 1.5f));
        REQUIRE(kit.applied_theme().has_value());
        CHECK(*kit.applied_theme() == autumn);
        CHECK(kit.ui_scale() == 1.5f);

        ui::imgui_frame_scope scope;
        kit.set_stock_style(stock_style::COMPAT);
        kit.apply_theme(autumn);
        const ImGuiStyle &style = ImGui::GetStyle();
        CHECK(to_colour(style.Colors[ImGuiCol_WindowBg]) == autumn.colours.panel);
        CHECK(to_colour(style.Colors[ImGuiCol_Border]) == autumn.colours.line2);
        CHECK(to_colour(style.Colors[ImGuiCol_TitleBg]) == autumn.colours.tabbar);
        CHECK(to_colour(style.Colors[ImGuiCol_ChildBg]).a == 0);
        CHECK(to_colour(style.Colors[ImGuiCol_FrameBg]) == autumn.colours.sunken);
        // In the canary style the stock-widget colours are the canary, the others as they were.
        kit.set_stock_style(stock_style::CANARY);
        CHECK(to_colour(style.Colors[ImGuiCol_FrameBg]) == CANARY_COLOUR);
        CHECK(to_colour(style.Colors[ImGuiCol_WindowBg]) == autumn.colours.panel);
    }

    TEST_CASE("kit_context - the global ImGui style keeps the theme's own scale while the tokens take the UI scale") {
        ui::imgui_frame_scope scope;
        kit_context kit;
        const ImGuiStyle defaults = ImGuiStyle();
        const ImGuiStyle &style = ImGui::GetStyle();
        theme value = kit_test::builtin("Midnight");
        REQUIRE(value.metrics.density == theme_density::COMFORTABLE);
        // The panels not migrated yet draw with this style and with fonts at fonts.size alone, so their paddings
        // stay ImGui's own at 13 px whatever the UI scale.
        for (const f32 uiScale : {1.0f, 1.5f, 2.0f}) {
            CAPTURE(uiScale);
            kit.apply_theme(value, uiScale);
            CHECK(kit.tokens().scale == uiScale);
            CHECK(style.WindowPadding.x == defaults.WindowPadding.x);
            CHECK(style.FramePadding.x == defaults.FramePadding.x);
            CHECK(style.FramePadding.y == defaults.FramePadding.y);
            CHECK(style.ItemSpacing.x == defaults.ItemSpacing.x);
            CHECK(style.IndentSpacing == defaults.IndentSpacing);
            CHECK(style.ScrollbarSize == 6.0f);
            CHECK(style.FrameRounding == doctest::Approx(value.metrics.rounding));
        }
        // A larger theme font scales the style by fonts.size / 13 alone; set_stock_style keeps that scale.
        value.fonts.size = 26.0f;
        kit.apply_theme(value, 1.5f);
        CHECK(kit.tokens().scale == doctest::Approx(3.0f));
        CHECK(style.ScrollbarSize == 12.0f);
        CHECK(style.FramePadding.x == defaults.FramePadding.x * 2.0f);
        kit.set_stock_style(stock_style::CANARY);
        CHECK(style.ScrollbarSize == 12.0f);
        CHECK(style.FramePadding.x == defaults.FramePadding.x * 2.0f);
        CHECK(to_colour(style.Colors[ImGuiCol_Button]) == CANARY_COLOUR);
    }

    TEST_CASE("kit_context - a new scale drops the icon meshes") {
        kit_test::kit_test_frame frame;
        kit_context &kit = frame.kit();
        (void) frame.frame([&] {
            painter::window().icon("play.play", math::vec2(0.0f, 0.0f), 14.0f, colour_token::BODY_TEXT);
        });
        CHECK(kit.icons().cached_meshes() == 1);
        kit.apply_theme(kit_test::builtin("Midnight"));
        CHECK(kit.icons().cached_meshes() == 1);
        kit.apply_theme(kit_test::builtin("Midnight"), 1.25f);
        CHECK(kit.icons().cached_meshes() == 0);
    }

    TEST_CASE("stock_colours - names every ImGuiCol once, in ImGui's order and by ImGui's name [kit_conformance]") {
        const std::span<const stock_colour> table = stock_colours();
        REQUIRE(table.size() == static_cast<usize>(ImGuiCol_COUNT));
        for (usize index = 0; index < table.size(); ++index) {
            CAPTURE(index);
            CHECK(table[index].index == static_cast<i32>(index));
            CHECK(table[index].name == std::string_view(ImGui::GetStyleColorName(static_cast<ImGuiCol>(index))));
        }
    }

    TEST_CASE("stock_colours - the groups of 3.16.7 with the phase 0 corrections [kit_conformance]") {
        const std::set<std::string_view> stockWidgets = {
            "FrameBg", "FrameBgHovered", "FrameBgActive", "MenuBarBg", "CheckMark", "SliderGrab", "SliderGrabActive",
            "Button", "ButtonHovered", "ButtonActive", "Header", "HeaderHovered", "HeaderActive", "PlotLines",
            "PlotLinesHovered", "PlotHistogram", "PlotHistogramHovered", "TableHeaderBg", "TextLink",
        };
        // With the five the reverse pass found nothing the editor draws reads (default_layout's reverse pass).
        const std::set<std::string_view> hidden = {
            "ChildBg", "BorderShadow", "ResizeGrip", "TableRowBg", "TableRowBgAlt", "TitleBgCollapsed",
            "TabSelectedOverline", "TabDimmedSelectedOverline", "DockingEmptyBg", "NavWindowingDimBg",
        };
        for (const stock_colour &entry : stock_colours()) {
            CAPTURE(entry.name);
            if (stockWidgets.contains(entry.name)) {
                CHECK(entry.group == stock_group::STOCK_WIDGET);
            } else if (hidden.contains(entry.name)) {
                CHECK(entry.group == stock_group::HIDDEN);
            } else {
                CHECK(entry.group == stock_group::PRIMITIVE);
            }
        }
        // Dock tab bars are filled with the title colours, and the splitters read Border and the resize grips.
        CHECK(row(ImGuiCol_TitleBg).token == colour_token::TABBAR);
        CHECK(row(ImGuiCol_TitleBgActive).token == colour_token::TABBAR);
        CHECK(row(ImGuiCol_Border).token == colour_token::LINE2);
        CHECK(row(ImGuiCol_ResizeGripHovered).token == colour_token::ACCENT);
        CHECK(row(ImGuiCol_ResizeGripActive).token == colour_token::ACCENT);
        CHECK(row(ImGuiCol_NavWindowingHighlight).group == stock_group::PRIMITIVE);
        CHECK(row(ImGuiCol_DockingPreview).alpha == DOCKING_PREVIEW_ALPHA);
        CHECK(row(ImGuiCol_TabSelected).token == colour_token::PANEL);
        CHECK(row(ImGuiCol_TabDimmedSelected).token == colour_token::PANEL);
        CHECK(to_string(stock_group::STOCK_WIDGET) == "stock_widget");
        CHECK(to_string(stock_group::HIDDEN) == "hidden");
        CHECK(to_string(static_cast<stock_group>(9)).empty());
    }

    TEST_CASE("resolve_stock_colour - hidden is clear, the canary is magenta, COMPAT mixes as the row says "
      "[kit_conformance]") {
        const token_set tokens = make_token_set(kit_test::builtin("Midnight"));
        CHECK(resolve_stock_colour(row(ImGuiCol_ChildBg), tokens, stock_style::COMPAT).a == 0);
        CHECK(resolve_stock_colour(row(ImGuiCol_ChildBg), tokens, stock_style::CANARY).a == 0);
        CHECK(resolve_stock_colour(row(ImGuiCol_Button), tokens, stock_style::CANARY) == CANARY_COLOUR);
        CHECK(resolve_stock_colour(row(ImGuiCol_Button), tokens, stock_style::COMPAT) ==
          tokens.colour(colour_token::CONTROL));
        // Primitives ignore the style.
        CHECK(resolve_stock_colour(row(ImGuiCol_Text), tokens, stock_style::CANARY) ==
          tokens.colour(colour_token::BODY_TEXT));
        CHECK(resolve_stock_colour(row(ImGuiCol_FrameBgHovered), tokens, stock_style::COMPAT) ==
          mix_theme_colours(tokens.colour(colour_token::SUNKEN), tokens.colour(colour_token::CONTROL), 0.6f));
        CHECK(resolve_stock_colour(row(ImGuiCol_ButtonHovered), tokens, stock_style::COMPAT) ==
          readable_mix(tokens.colour(colour_token::CONTROL), tokens.colour(colour_token::ACCENT_SOFT), 0.5f,
            tokens.colour(colour_token::BODY_TEXT)));
        // The docking preview is accent at 0.625, so ImGui's x0.4 for the target area shows 25 %.
        CHECK(resolve_stock_colour(row(ImGuiCol_DockingPreview), tokens, stock_style::COMPAT).a == 159);
        CHECK(CANARY_COLOUR == theme_colour{255, 0, 255, 254});
    }

    TEST_CASE("resolve_stock_colour - TextDisabled is the kit's hint colour, faint, in every built-in") {
        // ImGui draws its hints in TextDisabled whether the widget is enabled or not (every menu item's shortcut, a
        // placeholder, the TextDisabled lines); the kit draws its hints in faint, so the two match (3.16.12). As the
        // kit's disabled text it made an enabled shortcut darker than a disabled label beside it in High contrast.
        CHECK(row(ImGuiCol_TextDisabled).token == colour_token::FAINT);
        CHECK(row(ImGuiCol_TextDisabled).group == stock_group::PRIMITIVE);
        for (const std::string_view name : theme_names()) {
            CAPTURE(name);
            const theme &value = kit_test::builtin(name);
            const token_set tokens = make_token_set(value);
            const theme_colour hint = resolve_stock_colour(row(ImGuiCol_TextDisabled), tokens, stock_style::COMPAT);
            CHECK(hint == value.colours.faint);
            CHECK(hint == tokens.colour(colour_token::FAINT));
            CHECK(resolve_stock_colour(row(ImGuiCol_TextDisabled), tokens, stock_style::CANARY) == hint);
        }
        const token_set contrast = make_token_set(kit_test::builtin("High contrast"));
        CHECK(to_string(resolve_stock_colour(row(ImGuiCol_TextDisabled), contrast, stock_style::COMPAT)) == "#c4c4c4");
    }

    TEST_CASE("resolve_stock_colour - a stock popup is the popup surface and a modal dims under the shade") {
        // 3.16.12: the stock popups and tooltips take the kit's popup surface (head before), and the modal dim the
        // shade, black, which never lightens what it covers (line2 before, which greyed High contrast's black
        // workspace to #212121). The Ctrl+Tab list is off, so its dim is never drawn: hidden.
        CHECK(row(ImGuiCol_PopupBg).token == colour_token::POPUP);
        CHECK(row(ImGuiCol_ModalWindowDimBg).token == colour_token::SHADE);
        CHECK(row(ImGuiCol_NavWindowingDimBg).group == stock_group::HIDDEN);
        for (const std::string_view name : theme_names()) {
            CAPTURE(name);
            const token_set tokens = make_token_set(kit_test::builtin(name));
            for (const stock_style style : {stock_style::COMPAT, stock_style::CANARY}) {
                CHECK(resolve_stock_colour(row(ImGuiCol_PopupBg), tokens, style) == tokens.colour(colour_token::POPUP));
                const theme_colour dim = resolve_stock_colour(row(ImGuiCol_ModalWindowDimBg), tokens, style);
                CHECK(dim == tokens.colour(colour_token::SHADE));
                CHECK(dim.r == 0);
                CHECK(dim.g == 0);
                CHECK(dim.b == 0);
                CHECK(resolve_stock_colour(row(ImGuiCol_NavWindowingDimBg), tokens, style).a == 0);
            }
        }
        const token_set contrast = make_token_set(kit_test::builtin("High contrast"));
        CHECK(to_string(resolve_stock_colour(row(ImGuiCol_ModalWindowDimBg), contrast, stock_style::COMPAT)) ==
          "#000000b3");
    }

    TEST_CASE("resolve_stock_colour - a stock row's rest, hovered and held looks are told apart in every built-in") {
        const stock_colour &restRow = row(ImGuiCol_Header);
        const f32 hoveredStep = (row(ImGuiCol_HeaderHovered).mix - restRow.mix) / (1.0f - restRow.mix);
        CHECK(hoveredStep == doctest::Approx(1.0f / 3.0f));
        // HeaderActive's row holds Header's own look; its step is the selected family's held step.
        CHECK(row(ImGuiCol_HeaderActive).mix == restRow.mix);
        CHECK(row(ImGuiCol_HeaderActive).mixWith == restRow.mixWith);
        // Per built-in: Header, HeaderHovered and HeaderActive. Before the one state rule, HeaderActive went on
        // towards accentSoft, lighter than the hover (Midnight's #2d446f), or between rest and hovered (High
        // contrast's #7a6d08).
        constexpr std::array<std::array<std::string_view, 4>, 6> EXPECTED = {{
            {"Midnight", "#2a3750", "#2c3e60", "#1d2738"},
            {"Autumn", "#452717", "#512b17", "#301b10"},
            {"Deep Ocean", "#0f3648", "#0f3d4f", "#0b2632"},
            {"Aurora", "#252241", "#2a244f", "#1a182e"},
            {"Synthwave", "#3b1848", "#451947", "#291132"},
            {"High contrast", "#6e6208", "#867707", "#4d4506"},
        }};
        for (const std::array<std::string_view, 4> &expected : EXPECTED) {
            const std::string_view name = expected[0];
            CAPTURE(name);
            const token_set tokens = make_token_set(kit_test::builtin(name));
            const theme_colour rest = resolve_stock_colour(restRow, tokens, stock_style::COMPAT);
            const theme_colour hovered = resolve_stock_colour(row(ImGuiCol_HeaderHovered), tokens, stock_style::COMPAT);
            const theme_colour held = resolve_stock_colour(row(ImGuiCol_HeaderActive), tokens, stock_style::COMPAT);
            CHECK(to_string(rest) == expected[1]);
            CHECK(to_string(hovered) == expected[2]);
            CHECK(to_string(held) == expected[3]);
            CHECK(theme_colour_difference(rest, hovered) >= MIN_STATE_STEP);
            CHECK(theme_colour_difference(hovered, held) >= MIN_STATE_STEP);
            CHECK(theme_colour_difference(rest, held) >= MIN_HELD_STEP);
            // A row or tree node under the pointer lights on the panel, a menu item on the popup's head.
            for (const colour_token surface : {colour_token::PANEL, colour_token::HEAD}) {
                CAPTURE(to_string(surface));
                CHECK(theme_colour_difference(hovered, tokens.colour(surface)) >= MIN_STATE_STEP);
                CHECK(theme_colour_difference(held, tokens.colour(surface)) >= MIN_STATE_STEP);
            }
            // ImGui's one text colour reads on each; the row moves towards it hovered and away from it held, as the
            // kit's families do: lighter, then darker, under every built-in's light text.
            const theme_colour &text = tokens.colour(colour_token::BODY_TEXT);
            for (const theme_colour &fill : {rest, hovered, held}) {
                CHECK(theme_contrast_ratio(text, fill) >= MIN_TEXT_CONTRAST);
            }
            CHECK(theme_contrast_ratio(text, hovered) < theme_contrast_ratio(text, rest));
            CHECK(theme_contrast_ratio(text, held) > theme_contrast_ratio(text, rest));
            // The kit's rule: Header's hover a third of the way it has left towards accentSoft, its press the selected
            // family's held step away from the text.
            const state_steps steps = derive_state_steps(
              rest,
              tokens.colour(colour_token::ACCENT_SOFT),
              hoveredStep,
              SELECTED_HELD_MIX,
              text
            );
            CHECK(hovered == steps.hovered);
            CHECK(held == steps.held);
        }
        // High contrast: head towards the yellow by 0.55 and 0.7 both stopped at the white text's limit, 0.40 apart
        // (#857607, #847507), so a press showed nothing; held now goes away from the white text.
        const token_set contrast = make_token_set(kit_test::builtin("High contrast"));
        const theme_colour &head = contrast.colour(colour_token::HEAD);
        const theme_colour &yellow = contrast.colour(colour_token::ACCENT_SOFT);
        const theme_colour &white = contrast.colour(colour_token::BODY_TEXT);
        const theme_colour hoveredBefore = readable_mix(head, yellow, 0.55f, white);
        const theme_colour heldBefore = readable_mix(head, yellow, 0.7f, white);
        CHECK(theme_colour_difference(hoveredBefore, heldBefore) < MIN_STATE_STEP);
        // Deep Ocean: Header to head towards accentSoft by 0.55 was 1.82; by 0.6 the step shows.
        const token_set ocean = make_token_set(kit_test::builtin("Deep Ocean"));
        const theme_colour oceanRest = resolve_stock_colour(restRow, ocean, stock_style::COMPAT);
        const theme_colour before = readable_mix(
          ocean.colour(colour_token::HEAD),
          ocean.colour(colour_token::ACCENT_SOFT),
          0.55f,
          ocean.colour(colour_token::BODY_TEXT)
        );
        CHECK(theme_colour_difference(oceanRest, before) < MIN_STATE_STEP);
        // The canary still covers the three.
        CHECK(resolve_stock_colour(row(ImGuiCol_HeaderActive), ocean, stock_style::CANARY) == CANARY_COLOUR);
    }

    TEST_CASE("apply_stock_style - the COMPAT look keeps ImGui's text readable on every background a state picks") {
        for (const std::string_view name : theme_names()) {
            CAPTURE(name);
            const token_set tokens = make_token_set(kit_test::builtin(name));
            for (const stock_colour &entry : stock_colours()) {
                if (!entry.readable) {
                    continue;
                }
                CAPTURE(entry.name);
                const theme_colour background = resolve_stock_colour(entry, tokens, stock_style::COMPAT);
                const theme_colour base = tokens.colour(entry.token);
                const theme_colour text = tokens.colour(colour_token::BODY_TEXT);
                if (theme_contrast_ratio(text, base) >= MIN_TEXT_CONTRAST) {
                    CHECK(theme_contrast_ratio(text, background) >= MIN_TEXT_CONTRAST);
                }
            }
        }
    }

    TEST_CASE("apply_stock_style - metrics from a fresh style: density, rounding, square tabs, 6 px scrollbars") {
        ui::imgui_frame_scope scope;
        const theme &midnight = kit_test::builtin("Midnight");
        ImGuiStyle style = ImGuiStyle();
        apply_stock_style(midnight, 1.0f, stock_style::COMPAT, style);
        const ImGuiStyle defaults = ImGuiStyle();
        CHECK(style.FramePadding.x == defaults.FramePadding.x);
        CHECK(style.FrameRounding == midnight.metrics.rounding);
        CHECK(style.WindowRounding == midnight.metrics.rounding);
        CHECK(style.TabRounding == 0.0f);
        CHECK(style.ScrollbarSize == 6.0f);
        CHECK(style.ScrollbarRounding == 3.0f);
        CHECK(style.DockingSeparatorSize == 1.0f);
        for (const stock_colour &entry : stock_colours()) {
            CAPTURE(entry.name);
            CHECK(to_colour(style.Colors[entry.index]) ==
              resolve_stock_colour(entry, make_token_set(midnight), stock_style::COMPAT));
        }
        // Applying twice compounds nothing; a larger scale and the spacious density grow the paddings.
        apply_stock_style(midnight, 1.0f, stock_style::COMPAT, style);
        CHECK(style.FramePadding.x == defaults.FramePadding.x);
        theme spacious = midnight;
        spacious.metrics.density = theme_density::SPACIOUS;
        apply_stock_style(spacious, 2.0f, stock_style::CANARY, style);
        CHECK(style.FramePadding.x == std::round(defaults.FramePadding.x * 2.0f * 1.5f));
        CHECK(style.ScrollbarSize == 12.0f);
        CHECK(style.FrameRounding == doctest::Approx(midnight.metrics.rounding * 2.0f));
        CHECK(to_colour(style.Colors[ImGuiCol_Button]) == CANARY_COLOUR);
        theme compact = midnight;
        compact.metrics.density = theme_density::COMPACT;
        compact.metrics.rounding = std::nanf("");
        apply_stock_style(compact, 1.0f, stock_style::COMPAT, style);
        CHECK(style.ItemSpacing.x == std::round(defaults.ItemSpacing.x * 0.75f));
        CHECK(style.FrameRounding == 0.0f);
    }

    TEST_CASE("density_factor - three quarters, ImGui's own and one and a half") {
        CHECK(density_factor(theme_density::COMPACT) == 0.75f);
        CHECK(density_factor(theme_density::COMFORTABLE) == 1.0f);
        CHECK(density_factor(theme_density::SPACIOUS) == 1.5f);
        CHECK(density_factor(static_cast<theme_density>(7)) == 1.0f);
    }

    TEST_CASE("kit_context - set_stock_style rewrites the style once a theme was applied") {
        ui::imgui_frame_scope scope;
        kit_context kit;
        kit.set_stock_style(stock_style::CANARY);
        CHECK(kit.stock() == stock_style::CANARY);
        // No theme yet: ImGui's own style stays.
        CHECK(to_colour(ImGui::GetStyle().Colors[ImGuiCol_Button]) != CANARY_COLOUR);
        kit.apply_theme(kit_test::builtin("Synthwave"));
        CHECK(to_colour(ImGui::GetStyle().Colors[ImGuiCol_Button]) == CANARY_COLOUR);
        kit.set_stock_style(stock_style::COMPAT);
        CHECK(to_colour(ImGui::GetStyle().Colors[ImGuiCol_Button]) == kit_test::builtin("Synthwave").colours.control);
    }

    TEST_CASE("stock_canary_scope - pushes the canary on every stock-widget colour while the canary is on "
      "[kit_conformance]") {
        kit_test::kit_test_frame frame;
        kit_context &kit = frame.kit();
        usize stockWidgets = 0;
        for (const stock_colour &entry : stock_colours()) {
            stockWidgets += entry.group == stock_group::STOCK_WIDGET ? 1 : 0;
        }
        // The global style COMPAT (a Release editor's), so the scope's own canary shows and goes.
        kit.set_stock_style(stock_style::COMPAT);
        (void) frame.frame([&] {
            kit.set_canary_enabled(true);
            {
                const stock_canary_scope canary;
                CHECK(canary.pushed() == stockWidgets);
                CHECK(to_colour(ImGui::GetStyle().Colors[ImGuiCol_FrameBg]) == CANARY_COLOUR);
                CHECK(to_colour(ImGui::GetStyle().Colors[ImGuiCol_WindowBg]) != CANARY_COLOUR);
            }
            CHECK(to_colour(ImGui::GetStyle().Colors[ImGuiCol_FrameBg]) != CANARY_COLOUR);
            kit.set_canary_enabled(false);
            const stock_canary_scope off;
            CHECK(off.pushed() == 0);
        });
        // Without a current kit context it pushes nothing.
        set_current(nullptr);
        (void) frame.frame([&] {
            const stock_canary_scope none;
            CHECK(none.pushed() == 0);
        });
        set_current(&kit);
    }

    TEST_CASE("kit_context - end_frame counts canary vertices and warns once per window [kit_conformance]") {
        testing::log_capture log;
        kit_test::kit_test_frame frame;
        kit_context &kit = frame.kit();
        kit.set_canary_enabled(true);
        canary_report report = {};
        const auto stock_frame = [&](bool withStockWidget) {
            frame.scope().begin_frame();
            kit.begin_frame();
            ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
            ImGui::SetNextWindowSize(ImVec2(300.0f, 200.0f));
            (void) ImGui::Begin("Migrated", nullptr, ImGuiWindowFlags_NoSavedSettings);
            {
                const stock_canary_scope canary;
                if (withStockWidget) {
                    (void) ImGui::Button("Stock");
                }
            }
            ImGui::End();
            report = kit.end_frame();
            frame.scope().end_frame();
        };
        stock_frame(true);
        CHECK(report.vertices > 0);
        CHECK(report.windows == 1);
        CHECK(report.newWarnings == 1);
        CHECK(log.count(core::log_level::WARN) == 1);
        CHECK(log.contains(core::log_level::WARN, "Migrated"));
        stock_frame(true);
        CHECK(report.windows == 1);
        CHECK(report.newWarnings == 0);
        CHECK(log.count(core::log_level::WARN) == 1);
        CHECK(kit.canary_warnings() == 1);
        stock_frame(false);
        CHECK(report == canary_report{});
        // With the canary off nothing is counted.
        kit.set_canary_enabled(false);
        stock_frame(true);
        CHECK(report == canary_report{});
    }

    TEST_CASE("kit_context - a canary warning names a panel spelt in the chrome's spacers by its ### identity "
      "[kit_conformance]") {
        testing::log_capture log;
        kit_test::kit_test_frame frame;
        kit_context &kit = frame.kit();
        kit.set_canary_enabled(true);
        const auto stock_window = [&](const char *name, f32 x) {
            ImGui::SetNextWindowPos(ImVec2(x, 0.0f));
            ImGui::SetNextWindowSize(ImVec2(200.0f, 100.0f));
            (void) ImGui::Begin(name, nullptr, ImGuiWindowFlags_NoSavedSettings);
            {
                const stock_canary_scope canary;
                (void) ImGui::Button("Stock");
            }
            ImGui::End();
        };
        frame.scope().begin_frame();
        kit.begin_frame();
        // A docked panel's name: spacers U+E001 and U+E003 (2 and 8 px), then its identity.
        stock_window("\xEE\x80\x81\xEE\x80\x83###spelt", 0.0f);
        // A plain title before "###", and a name whose leading bytes are no spacer: both shown whole.
        stock_window("Plain###plain_id", 220.0f);
        stock_window("\xC3\xA9t\xC3\xA9###accented", 440.0f);
        const canary_report report = kit.end_frame();
        frame.scope().end_frame();
        CHECK(report.newWarnings == 3);
        REQUIRE(log.count(core::log_level::WARN) == 3);
        CHECK(log.contains(core::log_level::WARN, "'###spelt'"));
        CHECK_FALSE(log.contains(core::log_level::WARN, "\xEE\x80"));
        CHECK(log.contains(core::log_level::WARN, "'Plain###plain_id'"));
        CHECK(log.contains(core::log_level::WARN, "'\xC3\xA9t\xC3\xA9###accented'"));
    }

    TEST_CASE("kit_context - end_frame counts only the windows and the lists the frame drew") {
        testing::log_capture log;
        kit_test::kit_test_frame frame;
        kit_context &kit = frame.kit();
        kit.set_canary_enabled(true);
        const ImU32 canary = IM_COL32(CANARY_COLOUR.r, CANARY_COLOUR.g, CANARY_COLOUR.b, CANARY_COLOUR.a);
        canary_report report = {};
        const auto run = [&](bool window, bool foreground) {
            frame.scope().begin_frame();
            kit.begin_frame();
            if (window) {
                ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
                ImGui::SetNextWindowSize(ImVec2(300.0f, 200.0f));
                (void) ImGui::Begin("Closed later", nullptr, ImGuiWindowFlags_NoSavedSettings);
                {
                    const stock_canary_scope scope;
                    (void) ImGui::Button("Stock");
                }
                ImGui::End();
            }
            if (foreground) {
                ImGui::GetForegroundDrawList()->AddRectFilled(ImVec2(0.0f, 0.0f), ImVec2(4.0f, 4.0f), canary);
            }
            report = kit.end_frame();
            frame.scope().end_frame();
        };
        const auto stale_canary = [&](const ImDrawList &list) {
            constexpr ImU32 COLOUR_MASK = IM_COL32(255, 255, 255, 0);
            u32 count = 0;
            for (const ImDrawVert &vertex : list.VtxBuffer) {
                count += (vertex.col & COLOUR_MASK) == (canary & COLOUR_MASK) ? 1u : 0u;
            }
            return count;
        };

        run(true, false);
        CHECK(report.windows == 1);
        CHECK(report.vertices > 0);
        // The window is not begun the next frame: its draw list still holds the last frame's canary, drawn by none.
        run(false, false);
        CHECK(report == canary_report{});
        const ImGuiWindow *closed = ImGui::FindWindowByName("Closed later");
        REQUIRE(closed != nullptr);
        CHECK(stale_canary(*closed->DrawList) > 0);

        // The foreground list the same: counted in the frame that used it, not in the next one, during which it holds
        // the last frame's vertices until Render.
        run(false, true);
        CHECK(report.windows == 1);
        CHECK(report.vertices == 4);
        run(false, false);
        CHECK(report == canary_report{});
        CHECK(log.count(core::log_level::WARN) == 2);
    }

    TEST_CASE("kit_context - end_frame without an ImGui context reports nothing") {
        kit_context kit;
        kit.set_canary_enabled(true);
        CHECK(kit.end_frame() == canary_report{});
    }

    TEST_CASE("kit_context - injected metrics replace the typography's and nullptr restores them") {
        kit_context kit;
        const fixed_text_metrics fixed(0.5f, 2.0f);
        kit.set_metrics(&fixed);
        CHECK(&kit.metrics() == &fixed);
        CHECK(kit.metrics().measure(type_role::BODY, "abcd") == math::vec2(4.0f * 12.0f * 0.5f * 2.0f, 15.0f * 2.0f));
        kit.set_metrics(nullptr);
        CHECK(&kit.metrics() != &fixed);
        // Without fonts the typography measures nothing.
        CHECK(kit.metrics().measure(type_role::BODY, "abcd") == math::vec2(0.0f, 0.0f));
    }

    TEST_CASE("kit_context - acquire_splitter gives one splitter per depth and reuses them frame after frame") {
        kit_context kit;
        CHECK(kit.splitter_depth() == 0);
        ImDrawListSplitter &outer = kit.acquire_splitter();
        ImDrawListSplitter &inner = kit.acquire_splitter();
        CHECK(&outer != &inner);
        CHECK(kit.splitter_depth() == 2);
        kit.release_splitter();
        kit.release_splitter();
        CHECK(kit.splitter_depth() == 0);
        CHECK(&kit.acquire_splitter() == &outer);
        CHECK(&kit.acquire_splitter() == &inner);
        kit.release_splitter();
        kit.release_splitter();
        // One release too many asserts and leaves the depth at 0.
        CONJURE_CHECK_ASSERTS(kit.release_splitter());
        CHECK(kit.splitter_depth() == 0);
    }

    TEST_CASE("kit_context - the host and the preview look, begin_frame asserts while either is left open") {
        kit_context kit;
        CHECK(kit.host() == nullptr);
        CHECK(kit.preview_look() == item_state_flags::NONE);
        kit.set_preview_look(item_state_flags::HOVERED);
        CHECK(kit.preview_look() == item_state_flags::HOVERED);
        CONJURE_CHECK_ASSERTS(kit.begin_frame());
        kit.set_preview_look(item_state_flags::NONE);
        (void) kit.acquire_splitter();
        CONJURE_CHECK_ASSERTS(kit.begin_frame());
        kit.release_splitter();
        kit.begin_frame();
        CHECK(kit.frame() == 3);
    }

    TEST_CASE("kit_context - begin_frame starts a frame and empties the record") {
        kit_test::kit_test_frame frame;
        kit_context &kit = frame.kit();
        const u64 before = kit.frame();
        (void) frame.frame([] {
            const widget_scope scope("a", math::vec2(10.0f, 10.0f));
        });
        CHECK(kit.frame() == before + 1);
        CHECK(kit.record().items().size() == 1);
        CHECK(kit.record().frame() == kit.frame());
        kit.begin_frame();
        CHECK(kit.record().items().empty());
    }

    TEST_CASE("kit_context - tooltip_allowed: the pointer unless a popup closed since it moved, the keyboard by keys") {
        // The tooltip rule (3.16.12) as begin_frame notes ImGui's input: nothing without an ImGui context; the pointer
        // at once, until a popup closes, then again once the pointer moves; the keyboard's focus only on an item a
        // navigation key moved it to, after KEYBOARD_TOOLTIP_DELAY.
        {
            kit_context loose;
            CHECK_FALSE(loose.tooltip_allowed(1, false));
            CHECK_FALSE(loose.tooltip_allowed(1, true));
        }
        kit_test::kit_test_frame frame;
        kit_context &kit = frame.kit();
        ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        bool opening = false;
        u32 first = 0;
        const auto body = [&] {
            first = widget_id("first");
            (void) button("first", {.label = "First"}, rect::at(math::vec2(10.0f, 10.0f), math::vec2(80.0f, 24.0f)));
            (void) button("second", {.label = "Second"}, rect::at(math::vec2(10.0f, 40.0f), math::vec2(80.0f, 24.0f)));
            if (opening) {
                ImGui::OpenPopup("popup");
                opening = false;
            }
            if (ImGui::BeginPopup("popup")) {
                ImGui::EndPopup();
            }
        };
        frame.set_mouse(math::vec2(300.0f, 300.0f), false);
        (void) frame.frame(body);
        CHECK(kit.tooltip_allowed(first, false));
        CHECK_FALSE(kit.tooltip_allowed(first, true));
        // A popup opens and closes (Escape) while the pointer rests: the pointer's tooltips wait for it to move.
        opening = true;
        (void) frame.frame(body);
        (void) frame.frame(body);
        REQUIRE(ImGui::GetCurrentContext()->OpenPopupStack.Size == 1);
        CHECK(kit.tooltip_allowed(first, false));
        kit_test::key(ImGuiKey_Escape, true);
        (void) frame.frame(body);
        kit_test::key(ImGuiKey_Escape, false);
        (void) frame.frame(body);
        (void) frame.frame(body);
        REQUIRE(ImGui::GetCurrentContext()->OpenPopupStack.Size == 0);
        CHECK_FALSE(kit.tooltip_allowed(first, false));
        frame.set_mouse(math::vec2(301.0f, 300.0f), false);
        (void) frame.frame(body);
        CHECK(kit.tooltip_allowed(first, false));
        // The focus put on an item without a key: never the keyboard's tooltip.
        ImGui::SetFocusID(first, ImGui::FindWindowByName("Kit"));
        for (i32 index = 0; index < 90; ++index) {
            (void) frame.frame(body);
        }
        REQUIRE(ImGui::GetCurrentContext()->NavId == first);
        CHECK_FALSE(kit.tooltip_allowed(first, true));
        // Down moves it to the second: allowed there once it has rested KEYBOARD_TOOLTIP_DELAY, never on the first.
        kit_test::key(ImGuiKey_DownArrow, true);
        (void) frame.frame(body);
        kit_test::key(ImGuiKey_DownArrow, false);
        (void) frame.frame(body);
        (void) frame.frame(body);
        const u32 second = ImGui::GetCurrentContext()->NavId;
        REQUIRE(second != first);
        REQUIRE(second != 0);
        CHECK_FALSE(kit.tooltip_allowed(second, true));
        for (i32 index = 0; index < static_cast<i32>(60.0 * KEYBOARD_TOOLTIP_DELAY) + 2; ++index) {
            (void) frame.frame(body);
        }
        CHECK(kit.tooltip_allowed(second, true));
        CHECK_FALSE(kit.tooltip_allowed(first, true));
        CHECK_FALSE(kit.tooltip_allowed(0, true));
    }

    TEST_CASE("edit_session - click, type and Enter commit one edit") {
        kit_test::kit_test_frame frame;
        kit_context &kit = frame.kit();
        std::string value = "Alpha";
        const rect bounds = rect::at(math::vec2(20.0f, 20.0f), math::vec2(180.0f, 22.0f));
        edit_result result = {};
        u32 nameId = 0;
        const auto draw = [&] {
            (void) frame.frame([&] {
                nameId = field_id("name");
                result = test_field(kit, "name", value, bounds);
            });
        };
        frame.set_mouse(math::vec2(60.0f, 30.0f), false);
        draw();
        CHECK(result == edit_result{});
        frame.set_mouse(math::vec2(60.0f, 30.0f), true);
        draw();
        CHECK(result.started);
        CHECK(kit.edits().owns(nameId));
        frame.set_mouse(math::vec2(60.0f, 30.0f), false);
        draw();
        type_text("abc");
        draw();
        CHECK(result.changed);
        CHECK(value == "Alpha");
        key(ImGuiKey_Enter, true);
        draw();
        key(ImGuiKey_Enter, false);
        CHECK(result.committed);
        CHECK_FALSE(result.cancelled);
        CHECK(value == "Alphaabc");
        CHECK(kit.edits().owner() == 0);
    }

    TEST_CASE("edit_session - Escape cancels and leaves the value untouched") {
        kit_test::kit_test_frame frame;
        kit_context &kit = frame.kit();
        std::string value = "Beta";
        const rect bounds = rect::at(math::vec2(20.0f, 20.0f), math::vec2(180.0f, 22.0f));
        edit_result result = {};
        const auto draw = [&] {
            (void) frame.frame([&] {
                result = test_field(kit, "name", value, bounds);
            });
        };
        frame.set_mouse(math::vec2(60.0f, 30.0f), false);
        draw();
        frame.set_mouse(math::vec2(60.0f, 30.0f), true);
        draw();
        frame.set_mouse(math::vec2(60.0f, 30.0f), false);
        draw();
        type_text("zz");
        draw();
        key(ImGuiKey_Escape, true);
        draw();
        key(ImGuiKey_Escape, false);
        CHECK(result.cancelled);
        CHECK_FALSE(result.committed);
        CHECK(value == "Beta");
    }

    TEST_CASE("edit_session - a field displaced by one drawn before it collects its commit") {
        kit_test::kit_test_frame frame;
        kit_context &kit = frame.kit();
        std::string first = "one";
        std::string second = "two";
        const rect firstBounds = rect::at(math::vec2(20.0f, 20.0f), math::vec2(180.0f, 22.0f));
        const rect secondBounds = rect::at(math::vec2(20.0f, 60.0f), math::vec2(180.0f, 22.0f));
        edit_result firstResult = {};
        edit_result secondResult = {};
        const auto draw = [&] {
            (void) frame.frame([&] {
                // The first field is drawn before the second.
                firstResult = test_field(kit, "first", first, firstBounds);
                secondResult = test_field(kit, "second", second, secondBounds);
            });
        };
        frame.set_mouse(math::vec2(60.0f, 70.0f), false);
        draw();
        frame.set_mouse(math::vec2(60.0f, 70.0f), true);
        draw();
        CHECK(secondResult.started);
        frame.set_mouse(math::vec2(60.0f, 70.0f), false);
        draw();
        type_text("!");
        draw();
        CHECK(secondResult.changed);
        // A click on the first field, which is drawn earlier: it takes the session before the second runs.
        frame.set_mouse(math::vec2(60.0f, 30.0f), false);
        draw();
        frame.set_mouse(math::vec2(60.0f, 30.0f), true);
        draw();
        CHECK(firstResult.started);
        CHECK(secondResult.committed);
        CHECK(second == "two!");
        CHECK(first == "one");
        CHECK(kit.edits().pending_owner() == 0);
    }

    TEST_CASE("edit_session - begin cuts a long text to the buffer, collect ignores id 0, reset forgets everything") {
        kit_context kit;
        edit_session &session = kit.edits();
        const std::string longText(EDIT_BUFFER_SIZE + 50, 'x');
        session.begin(7, longText);
        CHECK(session.owns(7));
        CHECK_FALSE(session.owns(0));
        CHECK(session.buffer().size() == EDIT_BUFFER_SIZE - 1);
        // A second field displaces the first: its text waits in the pending slot.
        session.begin(8, "eight");
        CHECK(session.pending_owner() == 7);
        CHECK(session.buffer() == "eight");
        std::string text = "unchanged";
        edit_result result = {};
        CHECK_FALSE(session.collect(0, text, result));
        CHECK(session.collect(7, text, result));
        // A cut text is edited read-only: displaced without a change, it is a cancel and the value is left alone.
        CHECK(result.cancelled);
        CHECK_FALSE(result.committed);
        CHECK(text == "unchanged");
        CHECK(session.pending_owner() == 0);
        // The same text displaced again is a cancel.
        session.begin(9, "nine");
        std::string eight = "eight";
        edit_result eightResult = {};
        CHECK(session.collect(8, eight, eightResult));
        CHECK(eightResult.cancelled);
        session.reset();
        CHECK(session.owner() == 0);
        CHECK(session.pending_owner() == 0);
        CHECK(session.buffer().empty());
        // edit() for a field that does not hold the session does nothing.
        std::string untouched = "x";
        CHECK(session.edit(rect{}, 3, "##x", 0, nullptr, math::vec2(0.0f, 0.0f), untouched) == edit_result{});
    }
}
