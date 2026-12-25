#include "conjure/testing/doctest.h"

#include "module_test_support.h"

#include "conjure/core/enum_flags.h"
#include "conjure/core/json/document.h"
#include "conjure/core/result.h"
#include "conjure/core/string_id.h"
#include "conjure/editor/kit/containers.h"
#include "conjure/editor/kit/controls.h"
#include "conjure/editor/panel_desc.h"
#include "conjure/modules/module_context.h"
#include "conjure/modules/module_entry.h"
#include "conjure/modules/module_manager.h"
#include "conjure/modules/module_registrar.h"
#include "conjure/modules/module_registry.h"

#include <imgui.h>

#include <string>

using namespace conjure;
using namespace conjure::editor;

namespace {
    constexpr const char *ICON_SVG =
      "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 12 12\" fill=\"none\" stroke=\"currentColor\" "
      "stroke-width=\"1.5\"><path d=\"M6 1v10M1 6h10M2.5 2.5l7 7\"/></svg>";
    // A text element is outside the kit's SVG subset (3.16.6): the registry refuses the file.
    constexpr const char *BROKEN_ICON_SVG =
      "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 12 12\"><text x=\"1\" y=\"9\">x</text></svg>";

    void draw_stock_buttons(u32 count) {
        for (u32 index = 0; index < count; ++index) {
            ImGui::PushID(static_cast<int>(index));
            (void) ImGui::Button(editor_test::UI_PLUGIN_STOCK_BUTTON.data());
            ImGui::PopID();
        }
    }

    void draw_kit_panel(kit::panel_shell *shell, void *userData) {
        (void) userData;
        editor_test::ui_plugin_probe &probe = editor_test::ui_plugin();
        ++probe.kitDraws;
        probe.kitShell = shell;
        probe.kitShellVisible = shell != nullptr && shell->visible();
        kit::button_props props = {};
        props.label = "Press";
        (void) kit::button(editor_test::UI_PLUGIN_KIT_BUTTON, props);
        draw_stock_buttons(probe.kitStockButtons);
    }

    /// <summary>
    /// What a legacy panel draws with stock ImGui besides buttons, each reading a PRIMITIVE colour of the stock table
    /// (3.16.7): text, a hint, a separator, a bordered table, a tooltip, and a drag source with its drop target.
    /// </summary>
    void draw_showcase() {
        ImGui::TextUnformatted("Stock text");
        ImGui::TextDisabled("Stock hint");
        ImGui::Separator();
        if (ImGui::BeginTable("stock_table", 2, ImGuiTableFlags_Borders)) {
            for (int row = 0; row < 2; ++row) {
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::TextUnformatted("Cell");
                ImGui::TableNextColumn();
                ImGui::TextUnformatted("Cell");
            }
            ImGui::EndTable();
        }
        ImGui::BeginTooltip();
        ImGui::TextUnformatted("Stock tooltip");
        ImGui::EndTooltip();
        editor_test::ui_plugin_probe &probe = editor_test::ui_plugin();
        (void) ImGui::Button(editor_test::UI_PLUGIN_DRAG_SOURCE.data());
        const ImVec2 source = ImGui::GetItemRectMin() + ImGui::GetItemRectSize() * 0.5f;
        probe.dragSourceCentre = math::vec2(source.x, source.y);
        if (ImGui::BeginDragDropSource()) {
            const char payload = 'x';
            (void) ImGui::SetDragDropPayload(editor_test::UI_PLUGIN_PAYLOAD.data(), &payload, sizeof(payload));
            ImGui::TextUnformatted("Dragged");
            ImGui::EndDragDropSource();
        }
        (void) ImGui::Button(editor_test::UI_PLUGIN_DROP_TARGET.data());
        const ImVec2 target = ImGui::GetItemRectMin() + ImGui::GetItemRectSize() * 0.5f;
        probe.dropTargetCentre = math::vec2(target.x, target.y);
        if (ImGui::BeginDragDropTarget()) {
            (void) ImGui::AcceptDragDropPayload(editor_test::UI_PLUGIN_PAYLOAD.data());
            ImGui::EndDragDropTarget();
        }
    }

    void draw_legacy_panel(void *imguiContext, void *userData) {
        (void) userData;
        editor_test::ui_plugin_probe &probe = editor_test::ui_plugin();
        ++probe.legacyDraws;
        probe.legacyContext = imguiContext;
        probe.currentContextInLegacyDraw = ImGui::GetCurrentContext();
        draw_stock_buttons(probe.legacyStockButtons);
        if (probe.legacyShowcase) {
            draw_showcase();
        }
    }

    bool draw_drawer(kit::property_row *row, core::json::document *value, void *userData) {
        (void) userData;
        editor_test::ui_plugin_probe &probe = editor_test::ui_plugin();
        ++probe.drawerDraws;
        probe.drawerRow = row;
        probe.drawerValue = value != nullptr ? value->to_string() : std::string();
        probe.drawerRowReadOnly = row != nullptr && has_flag(row->field_marks(), kit::field_mark_flags::READ_ONLY);
        if (!probe.drawerEdits || value == nullptr) {
            return false;
        }
        value->set("tension", probe.drawerTension);
        if (probe.drawerDrag.has_value()) {
            kit::report_drag(*probe.drawerDrag);
        }
        return true;
    }

    modules::module_entry_status ui_plugin_entry(modules::module_context &context) {
        editor_test::ui_plugin_probe &probe = editor_test::ui_plugin();
        ++probe.loads;
        kit_icon_desc icon = {};
        icon.name = probe.iconName != nullptr ? probe.iconName : editor_test::UI_PLUGIN_ICON.data();
        icon.svg = probe.brokenIcon ? BROKEN_ICON_SVG : ICON_SVG;
        context.registrar().register_extension(icon);
        kit_panel_desc panel = {};
        panel.name = "tool";
        panel.title = "Tool";
        panel.icon = editor_test::UI_PLUGIN_ICON.data();
        panel.draw = &draw_kit_panel;
        panel.openByDefault = true;
        context.registrar().register_extension(panel);
        if (probe.registerLegacyPanel) {
            panel_desc legacy = {};
            legacy.title = "Legacy tool";
            legacy.draw = &draw_legacy_panel;
            legacy.openByDefault = true;
            context.registrar().register_extension(legacy);
        }
        kit_drawer_desc drawer = {};
        drawer.typeName = editor_test::UI_PLUGIN_DRAWER_TYPE.data();
        drawer.draw = &draw_drawer;
        context.registrar().register_extension(drawer);
        return modules::module_entry_status::OK;
    }

    // The manager keeps a pointer to the descriptor: a function-local static, conjure_static_module_ui_plugin().
    CONJURE_DECLARE_STATIC_MODULE(
      ui_plugin,
      R"({"schema": 1, "name": "test.ui_plugin", "version": "1.0.0", "kind": "plugin", "engine": "*"})",
      &ui_plugin_entry
    )
}

namespace editor_test {

    ui_plugin_probe &ui_plugin() noexcept {
        static ui_plugin_probe sProbe = {};
        return sProbe;
    }

    kit_drawer_draw_fn ui_plugin_drawer() noexcept {
        return &draw_drawer;
    }

    modules::module_id add_ui_plugin(headless_editor &editor) {
        ui_plugin() = {};
        const core::result<modules::module_id> added = editor.context().modules()->add_static_module(
          conjure_static_module_ui_plugin()
        );
        CONJURE_REQUIRE_OK(added);
        return added.value();
    }

    modules::module_id ui_plugin_id(headless_editor &editor) {
        return editor.context().modules()->registry().find(core::string_id(UI_PLUGIN_NAME));
    }
}
