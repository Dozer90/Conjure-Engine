#include "conjure/editor/kit/kit_context.h"

#include <imgui.h>

#include <algorithm>
#include <array>
#include <cmath>

// The stock colour table (docs/design/04b_editor_widget_kit.md 3.16.7, with the corrections of the phase 0 memos:
// TitleBg* and NavWindowingHighlight are PRIMITIVE, ResizeGripHovered and ResizeGripActive colour the dock splitters
// while hovered and held, Border colours them at rest, and the docking preview's alpha is 0.625, and with the rulings
// of 3.16.12: TextDisabled is the kit's hint colour, a stock row's hovered and held looks step as the kit's families
// do, a popup is the kit's popup surface and the modal dim its shade) and the ImGui style a theme gives.

namespace conjure::editor::kit {

    namespace {

        /*-------------------------------------------------------------------*/
        // The table

        using token = colour_token;

        [[nodiscard]] constexpr stock_colour primitive(
          ImGuiCol index,
          std::string_view name,
          colour_token colour,
          f32 alpha = 1.0f
        ) noexcept {
            stock_colour entry = {};
            entry.index = static_cast<i32>(index);
            entry.name = name;
            entry.group = stock_group::PRIMITIVE;
            entry.token = colour;
            entry.alpha = alpha;
            return entry;
        }

        [[nodiscard]] constexpr stock_colour primitive_mix(
          ImGuiCol index,
          std::string_view name,
          colour_token colour,
          colour_token mixWith,
          f32 mix
        ) noexcept {
            stock_colour entry = primitive(index, name, colour);
            entry.mixWith = mixWith;
            entry.mix = mix;
            return entry;
        }

        [[nodiscard]] constexpr stock_colour hidden(ImGuiCol index, std::string_view name) noexcept {
            stock_colour entry = {};
            entry.index = static_cast<i32>(index);
            entry.name = name;
            entry.group = stock_group::HIDDEN;
            entry.token = colour_token::CLEAR;
            entry.alpha = 0.0f;
            return entry;
        }

        /// <summary>
        /// A colour only stock widgets read; its COMPAT look is 'colour' towards 'mixWith' by 'mix', and with
        /// 'readable' the mix stops where ImGui's one text colour keeps its contrast (every label is drawn in it).
        /// </summary>
        [[nodiscard]] constexpr stock_colour stock_widget(
          ImGuiCol index,
          std::string_view name,
          colour_token colour,
          colour_token mixWith = colour_token::CLEAR,
          f32 mix = 0.0f,
          bool readable = false
        ) noexcept {
            stock_colour entry = {};
            entry.index = static_cast<i32>(index);
            entry.name = name;
            entry.group = stock_group::STOCK_WIDGET;
            entry.token = colour;
            entry.mixWith = mixWith;
            entry.mix = mix;
            entry.readable = readable;
            return entry;
        }

        constexpr std::array<stock_colour, ImGuiCol_COUNT> STOCK_COLOURS = {
            primitive(ImGuiCol_Text, "Text", token::BODY_TEXT),
            // ImGui's hint colour, enabled or not: every menu item's shortcut, a field's placeholder, the TextDisabled
            // lines. The kit draws its hints in faint, so the stock ones match (3.16.12). A disabled stock widget is
            // faded by DisabledAlpha on top.
            primitive(ImGuiCol_TextDisabled, "TextDisabled", token::FAINT),
            primitive(ImGuiCol_WindowBg, "WindowBg", token::PANEL),
            hidden(ImGuiCol_ChildBg, "ChildBg"),
            // The popups' surface (a stock popup, a tooltip), raised from panel as the kit's popups are (3.16.12).
            primitive(ImGuiCol_PopupBg, "PopupBg", token::POPUP),
            // Structural lines and the dock splitters at rest (memo correction 2).
            primitive(ImGuiCol_Border, "Border", token::LINE2),
            hidden(ImGuiCol_BorderShadow, "BorderShadow"),
            stock_widget(ImGuiCol_FrameBg, "FrameBg", token::SUNKEN),
            stock_widget(ImGuiCol_FrameBgHovered, "FrameBgHovered", token::SUNKEN, token::CONTROL, 0.6f),
            stock_widget(ImGuiCol_FrameBgActive, "FrameBgActive", token::CONTROL),
            // Dock tab bars are filled with the title colours, floating ones during NewFrame (memo correction 1). A
            // panel never collapses (NoCollapse), so nothing reads the collapsed title's (the reverse pass, 3.16.7).
            primitive(ImGuiCol_TitleBg, "TitleBg", token::TABBAR),
            primitive(ImGuiCol_TitleBgActive, "TitleBgActive", token::TABBAR),
            hidden(ImGuiCol_TitleBgCollapsed, "TitleBgCollapsed"),
            stock_widget(ImGuiCol_MenuBarBg, "MenuBarBg", token::MENU),
            primitive(ImGuiCol_ScrollbarBg, "ScrollbarBg", token::PANEL),
            primitive(ImGuiCol_ScrollbarGrab, "ScrollbarGrab", token::CONTROL_LINE),
            primitive_mix(
              ImGuiCol_ScrollbarGrabHovered,
              "ScrollbarGrabHovered",
              token::CONTROL_LINE,
              token::MUTED,
              0.35f
            ),
            primitive(ImGuiCol_ScrollbarGrabActive, "ScrollbarGrabActive", token::MUTED),
            stock_widget(ImGuiCol_CheckMark, "CheckMark", token::ACCENT),
            stock_widget(ImGuiCol_SliderGrab, "SliderGrab", token::ACCENT, token::CONTROL_LINE, 0.35f),
            stock_widget(ImGuiCol_SliderGrabActive, "SliderGrabActive", token::ACCENT),
            stock_widget(ImGuiCol_Button, "Button", token::CONTROL),
            stock_widget(ImGuiCol_ButtonHovered, "ButtonHovered", token::CONTROL, token::ACCENT_SOFT, 0.5f, true),
            stock_widget(ImGuiCol_ButtonActive, "ButtonActive", token::CONTROL, token::ACCENT_SOFT, 0.75f, true),
            // A stock row's look (a selected Selectable, an open collapsing header) and its hovered and held steps,
            // which also light a row, a tree node or a menu item under the pointer. The steps go through
            // derive_state_steps from Header (stock_row_steps), so they show in every built-in theme and move as the
            // kit's families do (3.16.12): HeaderHovered further along Header's mix, towards the text's side, and
            // HeaderActive, whose row holds Header's own mix, the selected family's held step away from it.
            stock_widget(ImGuiCol_Header, "Header", token::HEAD, token::ACCENT_SOFT, 0.4f, true),
            stock_widget(ImGuiCol_HeaderHovered, "HeaderHovered", token::HEAD, token::ACCENT_SOFT, 0.6f, true),
            stock_widget(ImGuiCol_HeaderActive, "HeaderActive", token::HEAD, token::ACCENT_SOFT, 0.4f, true),
            primitive(ImGuiCol_Separator, "Separator", token::LINE),
            primitive_mix(ImGuiCol_SeparatorHovered, "SeparatorHovered", token::LINE, token::ACCENT, 0.5f),
            primitive(ImGuiCol_SeparatorActive, "SeparatorActive", token::ACCENT),
            // Only the grip itself is hidden: the dock splitters read the hovered and held grip colours.
            hidden(ImGuiCol_ResizeGrip, "ResizeGrip"),
            primitive(ImGuiCol_ResizeGripHovered, "ResizeGripHovered", token::ACCENT),
            primitive(ImGuiCol_ResizeGripActive, "ResizeGripActive", token::ACCENT),
            primitive(ImGuiCol_TabHovered, "TabHovered", token::GHOST_HOVERED),
            primitive(ImGuiCol_Tab, "Tab", token::TABBAR),
            primitive(ImGuiCol_TabSelected, "TabSelected", token::PANEL),
            // The overlines are the kit's, a crisp 2 px bar on the selected tab of every node (TabBarOverlineSize is
            // 0, so ImGui draws none), and the dockspace's central node passes through (PassthruCentralNode): nothing
            // reads these three (the reverse pass, 3.16.7).
            hidden(ImGuiCol_TabSelectedOverline, "TabSelectedOverline"),
            primitive(ImGuiCol_TabDimmed, "TabDimmed", token::TABBAR),
            primitive(ImGuiCol_TabDimmedSelected, "TabDimmedSelected", token::PANEL),
            hidden(ImGuiCol_TabDimmedSelectedOverline, "TabDimmedSelectedOverline"),
            primitive(ImGuiCol_DockingPreview, "DockingPreview", token::ACCENT, DOCKING_PREVIEW_ALPHA),
            hidden(ImGuiCol_DockingEmptyBg, "DockingEmptyBg"),
            stock_widget(ImGuiCol_PlotLines, "PlotLines", token::MUTED),
            // ImGui's highlighted plot line, which stock code also draws warnings in: the theme's error role.
            stock_widget(ImGuiCol_PlotLinesHovered, "PlotLinesHovered", token::ERR),
            stock_widget(ImGuiCol_PlotHistogram, "PlotHistogram", token::ACCENT),
            stock_widget(
              ImGuiCol_PlotHistogramHovered,
              "PlotHistogramHovered",
              token::ACCENT,
              token::ACCENT_TEXT,
              0.35f
            ),
            stock_widget(ImGuiCol_TableHeaderBg, "TableHeaderBg", token::HEAD),
            // Data rules are line (3.16.3).
            primitive(ImGuiCol_TableBorderStrong, "TableBorderStrong", token::LINE),
            primitive(ImGuiCol_TableBorderLight, "TableBorderLight", token::LINE),
            hidden(ImGuiCol_TableRowBg, "TableRowBg"),
            hidden(ImGuiCol_TableRowBgAlt, "TableRowBgAlt"),
            stock_widget(ImGuiCol_TextLink, "TextLink", token::ACCENT),
            primitive(ImGuiCol_TextSelectedBg, "TextSelectedBg", token::ACCENT, 0.35f),
            primitive(ImGuiCol_DragDropTarget, "DragDropTarget", token::ACCENT),
            primitive(ImGuiCol_NavCursor, "NavCursor", token::FOCUS_RING),
            // The dock preview's drop-box outlines and split lines (memo correction 2).
            primitive(ImGuiCol_NavWindowingHighlight, "NavWindowingHighlight", token::ACCENT),
            // What lies behind a modal dims under the shade: black at the theme's own opacity, which never lightens it
            // (3.16.12). The Ctrl+Tab list's dim is never drawn: the kit turns that list off (the reverse pass).
            hidden(ImGuiCol_NavWindowingDimBg, "NavWindowingDimBg"),
            primitive(ImGuiCol_ModalWindowDimBg, "ModalWindowDimBg", token::SHADE),
        };

        [[nodiscard]] constexpr bool table_is_complete() noexcept {
            for (usize index = 0; index < STOCK_COLOURS.size(); ++index) {
                if (STOCK_COLOURS[index].index != static_cast<i32>(index) || STOCK_COLOURS[index].name.empty()) {
                    return false;
                }
            }
            return true;
        }

        static_assert(STOCK_COLOURS.size() == static_cast<usize>(ImGuiCol_COUNT), "one row per ImGuiCol entry");
        static_assert(table_is_complete(), "STOCK_COLOURS lists every ImGuiCol entry once, in ImGui's order");

        [[nodiscard]] constexpr const stock_colour &row_of(ImGuiCol index) noexcept {
            return STOCK_COLOURS[static_cast<usize>(index)];
        }

        [[nodiscard]] constexpr bool stock_rows_step_from_rest() noexcept {
            const stock_colour &rest = row_of(ImGuiCol_Header);
            const stock_colour &hovered = row_of(ImGuiCol_HeaderHovered);
            const stock_colour &held = row_of(ImGuiCol_HeaderActive);
            // The rest row is a parameter, not a capture: a reference initialised by a constant expression is no
            // odr-use, so Clang reports a capture of it as unneeded.
            const auto follows = [](const stock_colour &step, const stock_colour &base) {
                return step.token == base.token && step.mixWith == base.mixWith && step.readable == base.readable;
            };
            const bool hoveredFurther = rest.mix > 0.0f && rest.mix < hovered.mix && hovered.mix <= 1.0f;
            return follows(hovered, rest) && follows(held, rest) && hoveredFurther && held.mix == rest.mix;
        }

        static_assert(
          stock_rows_step_from_rest(),
          "HeaderHovered mixes further along Header's own mix, and HeaderActive holds Header's mix"
        );

        /// <summary>
        /// A row's colour before its alpha: 'token' moved towards 'mixWith' by 'mix', through readable_mix under the
        /// text when the row is 'readable'.
        /// </summary>
        [[nodiscard]] theme_colour mixed_colour(const stock_colour &entry, const token_set &tokens) noexcept {
            const theme_colour &colour = tokens.colour(entry.token);
            if (!(entry.mix > 0.0f)) {
                return colour;
            }
            if (entry.readable) {
                const theme_colour &text = tokens.colour(colour_token::BODY_TEXT);
                return readable_mix(colour, tokens.colour(entry.mixWith), entry.mix, text);
            }
            return mix_theme_colours(colour, tokens.colour(entry.mixWith), entry.mix);
        }

        /// <summary>
        /// A stock row's hovered and held looks (HeaderHovered, HeaderActive): steps from its look at rest (Header)
        /// through derive_state_steps, so they lie MIN_STATE_STEP from it and from each other and move as the kit's
        /// families do (3.16.12). The hovered step is the part of the way left after Header's mix that HeaderHovered's
        /// row asks for (head towards accentSoft by 0.6 is a third of the way on from Header's 0.4); the held step is
        /// the selected family's, SELECTED_HELD_MIX towards the pole away from the text.
        /// </summary>
        [[nodiscard]] state_steps stock_row_steps(const token_set &tokens) noexcept {
            const stock_colour &rest = row_of(ImGuiCol_Header);
            const f32 hoveredStep = (row_of(ImGuiCol_HeaderHovered).mix - rest.mix) / (1.0f - rest.mix);
            return derive_state_steps(
              mixed_colour(rest, tokens),
              tokens.colour(rest.mixWith),
              hoveredStep,
              SELECTED_HELD_MIX,
              tokens.colour(colour_token::BODY_TEXT)
            );
        }

        [[nodiscard]] u8 to_channel(f32 value) noexcept {
            if (!(value > 0.0f)) {
                return 0;
            }
            return static_cast<u8>(std::lround(std::min(value, 255.0f)));
        }

        [[nodiscard]] ImVec4 to_imvec4(const theme_colour &colour) noexcept {
            return ImVec4(
              static_cast<f32>(colour.r) / 255.0f,
              static_cast<f32>(colour.g) / 255.0f,
              static_cast<f32>(colour.b) / 255.0f,
              static_cast<f32>(colour.a) / 255.0f
            );
        }
    }

    std::string_view to_string(stock_group group) noexcept {
        switch (group) {
            case stock_group::PRIMITIVE:
                return "primitive";
            case stock_group::HIDDEN:
                return "hidden";
            case stock_group::STOCK_WIDGET:
                return "stock_widget";
        }
        return {};
    }

    std::span<const stock_colour> stock_colours() noexcept {
        return STOCK_COLOURS;
    }

    theme_colour resolve_stock_colour(const stock_colour &entry, const token_set &tokens, stock_style style) noexcept {
        if (entry.group == stock_group::HIDDEN) {
            return theme_colour{0, 0, 0, 0};
        }
        if (entry.group == stock_group::STOCK_WIDGET && style == stock_style::CANARY) {
            return CANARY_COLOUR;
        }
        theme_colour colour = mixed_colour(entry, tokens);
        if (entry.index == ImGuiCol_HeaderHovered) {
            colour = stock_row_steps(tokens).hovered;
        } else if (entry.index == ImGuiCol_HeaderActive) {
            colour = stock_row_steps(tokens).held;
        }
        colour.a = to_channel(static_cast<f32>(colour.a) * std::clamp(entry.alpha, 0.0f, 1.0f));
        return colour;
    }

    f32 density_factor(theme_density density) noexcept {
        switch (density) {
            case theme_density::COMPACT:
                return 0.75f;
            case theme_density::SPACIOUS:
                return 1.5f;
            case theme_density::COMFORTABLE:
                break;
        }
        return 1.0f;
    }

    void apply_stock_style(const theme &value, f32 uiScale, stock_style style, ImGuiStyle &target) {
        const token_set tokens = make_token_set(value, uiScale);

        // A fresh style each time: ScaleAllSizes multiplies, so scaling the current style would compound.
        ImGuiStyle derived = ImGuiStyle();
        if (tokens.scale != 1.0f) {
            derived.ScaleAllSizes(tokens.scale);
        }
        const f32 density = density_factor(value.metrics.density);
        const auto spaced = [density](const ImVec2 &spacing) noexcept {
            return ImVec2(std::round(spacing.x * density), std::round(spacing.y * density));
        };
        derived.WindowPadding = spaced(derived.WindowPadding);
        derived.FramePadding = spaced(derived.FramePadding);
        derived.CellPadding = spaced(derived.CellPadding);
        derived.ItemSpacing = spaced(derived.ItemSpacing);
        derived.ItemInnerSpacing = spaced(derived.ItemInnerSpacing);
        derived.IndentSpacing = std::round(derived.IndentSpacing * density);

        const f32 rounding = std::isfinite(value.metrics.rounding) ?
          std::clamp(value.metrics.rounding, 0.0f, MAX_ROUNDING) * tokens.scale :
          0.0f;
        derived.WindowRounding = rounding;
        derived.ChildRounding = rounding;
        derived.PopupRounding = rounding;
        derived.FrameRounding = rounding;
        derived.GrabRounding = rounding;

        // The kit's chrome (3.16.3, 3.16.8, 3.16.12): square tabs without borders, the 6 px token-coloured scrollbar,
        // 1 px splitters. The tab bar's line and the selected tab's overline are the dock chrome's own (ImGui draws
        // its 2 px overline anti-aliased half a pixel down, so it blurs: phase 0 correction 7).
        derived.TabRounding = 0.0f;
        derived.TabBorderSize = 0.0f;
        derived.TabBarBorderSize = 0.0f;
        derived.TabBarOverlineSize = 0.0f;
        derived.ScrollbarSize = tokens.px(metric::SCROLLBAR);
        derived.ScrollbarRounding = tokens.px(metric::SCROLLBAR) * 0.5f;
        derived.DockingSeparatorSize = tokens.px(metric::LINE_WIDTH);

        for (const stock_colour &entry : STOCK_COLOURS) {
            derived.Colors[entry.index] = to_imvec4(resolve_stock_colour(entry, tokens, style));
        }
        target = derived;
    }
}
