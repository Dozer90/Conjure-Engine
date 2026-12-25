#pragma once

#include "editor_test_support.h"

#include "conjure/core/math.h"
#include "conjure/core/types.h"
#include "conjure/editor/kit_panel_desc.h"
#include "conjure/modules/module_types.h"

#include <optional>
#include <string>
#include <string_view>

// A plugin module with editor UI records (docs/design/04b_editor_widget_kit.md 3.16.9), registered as a static module
// of a headless editor's module manager: what a module built per docs/handbook/module-system/creating-a-module.md
// registers, without a binary to build. It brings a kit panel ("tool", with the plugin's icon), a legacy panel
// ("Legacy tool", COMPAT), a kit icon and a kit drawer; what each draw does and saw is in ui_plugin().

namespace editor_test {

    inline constexpr std::string_view UI_PLUGIN_NAME = "test.ui_plugin";
    inline constexpr std::string_view UI_PLUGIN_KIT_PANEL = "test.ui_plugin.tool";             // "<module>.<name>"
    inline constexpr std::string_view UI_PLUGIN_LEGACY_PANEL = "test.ui_plugin.Legacy tool";   // "<module>.<title>"
    inline constexpr std::string_view UI_PLUGIN_ICON = "test.ui_plugin.spark";
    inline constexpr std::string_view UI_PLUGIN_DRAWER_TYPE = "test::spline_settings";

    /// <summary>
    /// The kit button the plugin's kit panel draws (its key in the frame record), and the label of the stock buttons.
    /// </summary>
    inline constexpr std::string_view UI_PLUGIN_KIT_BUTTON = "plugin_press";
    inline constexpr std::string_view UI_PLUGIN_STOCK_BUTTON = "Stock button";

    /// <summary>
    /// The legacy panel's showcase (ui_plugin_probe::legacyShowcase): the labels of its stock drag source and drop
    /// target, and the payload type between them.
    /// </summary>
    inline constexpr std::string_view UI_PLUGIN_DRAG_SOURCE = "Drag source";
    inline constexpr std::string_view UI_PLUGIN_DROP_TARGET = "Drop target";
    inline constexpr std::string_view UI_PLUGIN_PAYLOAD = "test.ui_plugin.payload";

    /// <summary>
    /// What the plugin's callbacks do and saw. add_ui_plugin() resets it.
    /// </summary>
    struct ui_plugin_probe {
        conjure::u32 loads = 0;
        conjure::u32 kitDraws = 0;
        conjure::u32 legacyDraws = 0;
        conjure::editor::kit::panel_shell *kitShell = nullptr;     // what the last kit draw received
        bool kitShellVisible = false;                               // and whether that shell showed its contents
        void *legacyContext = nullptr;                              // what the last legacy draw received
        void *currentContextInLegacyDraw = nullptr;                 // ImGui's current context during it
        conjure::u32 kitStockButtons = 0;                           // stock buttons the kit panel submits too
        conjure::u32 legacyStockButtons = 1;                        // stock buttons the legacy panel submits
        bool legacyShowcase = false;                                // the legacy panel also draws stock text, a
                                                                    // hint, a separator, a bordered table, a
                                                                    // tooltip and a drag source and its drop target
                                                                    // (UI_PLUGIN_DRAG_SOURCE, UI_PLUGIN_DROP_TARGET)
        conjure::math::vec2 dragSourceCentre = conjure::math::vec2(0.0f);   // where the showcase drew them last
        conjure::math::vec2 dropTargetCentre = conjure::math::vec2(0.0f);
        bool registerLegacyPanel = true;
        bool brokenIcon = false;                                    // the icon's SVG is outside the kit's subset
        const char *iconName = nullptr;                             // the icon's name; nullptr: UI_PLUGIN_ICON
        conjure::u32 drawerDraws = 0;                               // calls of the drawer's callback
        conjure::editor::kit::property_row *drawerRow = nullptr;    // the row the last call received
        std::string drawerValue = "";                               // the value it received, as JSON text
        bool drawerRowReadOnly = false;                             // that row's fields were READ_ONLY
        bool drawerEdits = false;                                   // the drawer sets the value's "tension" to
                                                                    // drawerTension and returns true
        conjure::f64 drawerTension = 0.75;                          // UI_PLUGIN_DRAWER_TENSION until a test sets it
        std::optional<bool> drawerDrag = std::nullopt;              // it reports the write as a drag's: whether as
                                                                    // its first (kit::report_drag)
    };

    /// <summary>
    /// The value the plugin's drawer writes into "tension" while ui_plugin_probe::drawerEdits is set.
    /// </summary>
    inline constexpr conjure::f64 UI_PLUGIN_DRAWER_TENSION = 0.75;

    /// <summary>
    /// The plugin's probe (one per test executable).
    /// </summary>
    [[nodiscard]] ui_plugin_probe &ui_plugin() noexcept;

    /// <summary>
    /// The plugin's drawer callback (kit_drawer_desc::draw), to compare with the consumer's entry.
    /// </summary>
    [[nodiscard]] conjure::editor::kit_drawer_draw_fn ui_plugin_drawer() noexcept;

    /// <summary>
    /// Registers the plugin with the editor's module manager (not loaded yet) and resets the probe.
    /// </summary>
    [[nodiscard]] conjure::modules::module_id add_ui_plugin(headless_editor &editor);

    /// <summary>
    /// The plugin's id now (an unload retires the one it had).
    /// </summary>
    [[nodiscard]] conjure::modules::module_id ui_plugin_id(headless_editor &editor);
}
