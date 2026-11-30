#include "conjure/testing/doctest.h"

#include "conjure/core/string_id.h"
#include "conjure/core/types.h"
#include "conjure/editor/kit_panel_desc.h"
#include "conjure/editor/panel_desc.h"
#include "conjure/modules/module_registrar.h"
#include "conjure/modules/module_registration_set.h"

#include <string_view>
#include <type_traits>

// kit_panel_desc.h: the front-door records of module-authored editor UI (docs/design/04b_editor_widget_kit.md 3.16.9),
// trivially copyable extension records a module registers.

using namespace conjure;
using namespace conjure::editor;

namespace {
    struct draw_log {
        u32 panels = 0;
        u32 drawers = 0;
        kit::panel_shell *shell = nullptr;
        kit::property_row *row = nullptr;
        core::json::document *value = nullptr;
    };

    void log_panel(kit::panel_shell *shell, void *userData) {
        draw_log &log = *static_cast<draw_log *>(userData);
        ++log.panels;
        log.shell = shell;
    }

    bool log_drawer(kit::property_row *row, core::json::document *value, void *userData) {
        draw_log &log = *static_cast<draw_log *>(userData);
        ++log.drawers;
        log.row = row;
        log.value = value;
        return log.drawers % 2 == 0;
    }
}

TEST_SUITE("editor/kit_panel_desc") {

    TEST_CASE("kit_panel_desc - the records are trivially copyable, each at its own extension point, sane at rest") {
        static_assert(std::is_trivially_copyable_v<kit_panel_desc>);
        static_assert(std::is_trivially_copyable_v<kit_icon_desc>);
        static_assert(std::is_trivially_copyable_v<kit_drawer_desc>);
        CHECK(kit_panel_desc::EXTENSION_POINT == core::string_id("editor.kit_panel"));
        CHECK(kit_icon_desc::EXTENSION_POINT == core::string_id("editor.kit_icon"));
        CHECK(kit_drawer_desc::EXTENSION_POINT == core::string_id("editor.kit_drawer"));
        // Four points, none of them the legacy record's: a consumer never reads one record as another.
        CHECK(kit_panel_desc::EXTENSION_POINT != panel_desc::EXTENSION_POINT);
        CHECK(kit_icon_desc::EXTENSION_POINT != kit_panel_desc::EXTENSION_POINT);
        CHECK(kit_drawer_desc::EXTENSION_POINT != kit_icon_desc::EXTENSION_POINT);

        const kit_panel_desc panel = {};
        CHECK(panel.name == nullptr);
        CHECK(panel.title == nullptr);
        CHECK(panel.icon == nullptr);
        CHECK(panel.draw == nullptr);
        CHECK(panel.userData == nullptr);
        CHECK(panel.openByDefault);
        const kit_icon_desc icon = {};
        CHECK(icon.name == nullptr);
        CHECK(icon.svg == nullptr);
        const kit_drawer_desc drawer = {};
        CHECK(drawer.typeName == nullptr);
        CHECK(drawer.draw == nullptr);
        CHECK(drawer.userData == nullptr);
    }

    TEST_CASE("kit_panel_desc - the callbacks receive the shell, the row, the value and the user data") {
        draw_log log = {};
        kit_panel_desc panel = {};
        panel.draw = &log_panel;
        panel.userData = &log;
        kit::panel_shell *shell = reinterpret_cast<kit::panel_shell *>(&log);
        panel.draw(shell, panel.userData);
        CHECK(log.panels == 1);
        CHECK(log.shell == shell);

        kit_drawer_desc drawer = {};
        drawer.draw = &log_drawer;
        drawer.userData = &log;
        kit::property_row *row = reinterpret_cast<kit::property_row *>(&log.row);
        core::json::document *value = reinterpret_cast<core::json::document *>(&log.value);
        CHECK_FALSE(drawer.draw(row, value, drawer.userData));
        CHECK(drawer.draw(row, value, drawer.userData));
        CHECK(log.drawers == 2);
        CHECK(log.row == row);
        CHECK(log.value == value);
    }

    TEST_CASE("kit_panel_desc - a registrar stores each record at its point and a consumer reads it back whole") {
        modules::module_registration_set set = {};
        modules::module_registrar registrar(set);
        draw_log log = {};
        kit_panel_desc panel = {};
        panel.name = "tool";
        panel.title = "Tool";
        panel.icon = "plugin.tool";
        panel.draw = &log_panel;
        panel.userData = &log;
        panel.openByDefault = false;
        registrar.register_extension(panel);
        kit_icon_desc icon = {};
        icon.name = "plugin.tool";
        icon.svg = "<svg/>";
        registrar.register_extension(icon);
        kit_drawer_desc drawer = {};
        drawer.typeName = "plugin::settings";
        drawer.draw = &log_drawer;
        drawer.userData = &log;
        registrar.register_extension(drawer);

        const auto panels = modules::extensions_of<kit_panel_desc>(set);
        REQUIRE(panels.size() == 1);
        CHECK(std::string_view(panels[0]->name) == "tool");
        CHECK(std::string_view(panels[0]->title) == "Tool");
        CHECK(std::string_view(panels[0]->icon) == "plugin.tool");
        CHECK(panels[0]->draw == &log_panel);
        CHECK(panels[0]->userData == &log);
        CHECK_FALSE(panels[0]->openByDefault);
        const auto icons = modules::extensions_of<kit_icon_desc>(set);
        REQUIRE(icons.size() == 1);
        CHECK(std::string_view(icons[0]->svg) == "<svg/>");
        const auto drawers = modules::extensions_of<kit_drawer_desc>(set);
        REQUIRE(drawers.size() == 1);
        CHECK(std::string_view(drawers[0]->typeName) == "plugin::settings");
        CHECK(drawers[0]->draw == &log_drawer);
        // The records stay apart from the legacy panel record.
        CHECK(modules::extensions_of<panel_desc>(set).empty());
    }
}
