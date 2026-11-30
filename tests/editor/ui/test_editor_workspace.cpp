#include "conjure/testing/doctest.h"

#include "conjure/testing/log_capture.h"

#include "editor_test_support.h"

#include "editor/kit/item_probe.h"
#include "editor/ui/ui_forms.h"
#include "kit/support/kit_test_support.h"
#include "ui/draw_test_support.h"

#include "conjure/core/platform_detect.h"
#include "conjure/core/string_id.h"
#include "conjure/core/uuid.h"
#include "conjure/editor/command_registry.h"
#include "conjure/editor/editor_command.h"
#include "conjure/editor/kit/kit_context.h"
#include "conjure/editor/kit/paint.h"
#include "conjure/editor/kit/popups.h"
#include "conjure/editor/kit/record.h"
#include "conjure/editor/kit/tokens.h"
#include "conjure/editor/panel_desc.h"
#include "conjure/editor/play_controller.h"
#include "conjure/editor/schema_validator.h"
#include "conjure/editor/selection_set.h"
#include "conjure/editor/theme.h"
#include "conjure/editor/theme_library.h"
#include "conjure/editor/ui/editor_workspace.h"
#include "conjure/editor/ui/gizmo_controller.h"
#include "conjure/editor/ui/imgui_frame_scope.h"
#include "conjure/editor/ui/panels/asset_browser_panel.h"
#include "conjure/editor/ui/panels/inspector_panel.h"
#include "conjure/editor/ui/panels/theme_editor_panel.h"
#include "conjure/editor/ui/panels/toolbar_panel.h"
#include "conjure/editor/ui/panels/viewport_panel.h"
#include "conjure/editor/ui/start_screen.h"
#include "conjure/editor/ui/status_bar.h"
#include "conjure/editor/undo_stack.h"
#include "conjure/editor/user_settings.h"
#include "conjure/engine/engine_version.h"
#include "conjure/engine/project.h"
#include "conjure/modules/module_context.h"
#include "conjure/modules/module_entry.h"
#include "conjure/modules/module_manager.h"
#include "conjure/modules/module_registrar.h"
#include "conjure/modules/module_registry.h"
#include "conjure/modules/module_types.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <array>
#include <cfloat>
#include <cmath>
#include <filesystem>
#include <format>
#include <fstream>
#include <initializer_list>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

// editor_workspace.h: the dockspace and its default layout, the layout file, the panels, the menus' requests, the
// global shortcuts, Save scene as, the unsaved-changes prompt and the start screen without a project.

using namespace conjure;
using namespace conjure::editor;
using namespace conjure::editor::ui;

namespace {
    constexpr std::array<std::string_view, 6> THEMES = {
        "Midnight", "Autumn", "Deep Ocean", "Aurora", "Synthwave", "High contrast",
    };

    /// <summary>
    /// One frame of the workspace, in a kit frame of the test's ui_kit (as editor_layer brackets it).
    /// </summary>
    /// <summary>
    /// Counts the items ImGui registers in the main menu bar and in popup windows by whether the canary was pushed on
    /// the stock-widget colours as they were submitted (PlotLines, which nothing else pushes): what a stock widget
    /// there would draw in. A surface drawn outside a stock_canary_scope (3.16.7) would hide one from the canary.
    /// Passes every event on to the probe installed before it.
    /// </summary>
    class canary_coverage_probe final : public kit::detail::item_probe {
        private:
            kit::detail::item_probe *mPrevious = nullptr;

        public:
            u32 covered = 0;
            u32 uncovered = 0;

        public:
            canary_coverage_probe() :
                mPrevious(kit::detail::install_item_probe(this)) {}

            ~canary_coverage_probe() override {
                (void) kit::detail::install_item_probe(mPrevious);
            }

            canary_coverage_probe(const canary_coverage_probe &) = delete;
            canary_coverage_probe &operator=(const canary_coverage_probe &) = delete;

        public:
            void on_item(const kit::detail::item_event &event) override {
                if (mPrevious != nullptr) {
                    mPrevious->on_item(event);
                }
                const ImGuiWindow *window = event.context != nullptr ? event.context->CurrentWindow : nullptr;
                if (event.window || window == nullptr || window->RootWindow == nullptr) {
                    return;
                }
                const ImGuiWindowFlags flags = window->RootWindow->Flags;
                if ((flags & (ImGuiWindowFlags_Popup | ImGuiWindowFlags_MenuBar)) == 0) {
                    return;
                }
                const ImVec4 &colour = event.context->Style.Colors[ImGuiCol_PlotLines];
                const theme_colour &canary = kit::CANARY_COLOUR;
                const bool magenta = colour.x == static_cast<f32>(canary.r) / 255.0f &&
                  colour.y == static_cast<f32>(canary.g) / 255.0f && colour.z == static_cast<f32>(canary.b) / 255.0f;
                if (magenta) {
                    ++covered;
                } else {
                    ++uncovered;
                }
            }

            void reset() noexcept {
                covered = 0;
                uncovered = 0;
            }
    };

    void draw_frame(editor_test::headless_editor &editor, editor_workspace &workspace, imgui_frame_scope &scope) {
        workspace.update(editor.context());
        scope.begin_frame();
        {
            const editor_test::kit_frame frame(editor.context());
            workspace.draw(editor.context());
        }
        scope.end_frame();
    }

    /// <summary>
    /// The modifier ImGui matches against ImGuiMod_Ctrl in shortcuts: with macOS behaviours on, AddKeyEvent swaps
    /// Ctrl and Super, so the Cmd key (Super) is what reaches a Ctrl shortcut.
    /// </summary>
    [[nodiscard]] ImGuiKey shortcut_modifier() {
        return ImGui::GetIO().ConfigMacOSXBehaviors ? ImGuiMod_Super : ImGuiMod_Ctrl;
    }

    /// <summary>
    /// The ImGui window of the panel registered as 'name' (windows are "<title>###<name>").
    /// </summary>
    [[nodiscard]] ImGuiWindow *panel_window(std::string_view name) {
        const std::string label = editor_panel::window_name_for("", name);
        return ImGui::FindWindowByName(label.c_str());
    }

    [[nodiscard]] std::filesystem::path layout_path(const editor_test::headless_editor &editor) {
        return editor.project_directory() / ".conjure" / "editor_layout.ini";
    }

    [[nodiscard]] usize default_open_count(editor_workspace &workspace) {
        usize count = 0;
        for (const panel_descriptor &descriptor : workspace.panels().descriptors()) {
            count += descriptor.openByDefault ? 1 : 0;
        }
        return count;
    }

    /// <summary>
    /// A workspace with the built-in panels and the project's layout file, as the UI layer sets it up.
    /// </summary>
    void set_up(editor_test::headless_editor &editor, editor_workspace &workspace) {
        workspace.set_layout_file(std::string(LAYOUT_FILE));
        workspace.create_default_panels(editor.context());
    }

    /// <summary>
    /// Presses and releases Escape over two frames, with keyboard navigation on as the editor's ImGui layer has it
    /// (ImGui closes a menu or a popup list on Escape only through it; a kit dialog reads Escape itself).
    /// </summary>
    void press_escape(editor_test::headless_editor &editor, editor_workspace &workspace, imgui_frame_scope &scope) {
        ImGuiIO &io = ImGui::GetIO();
        const ImGuiConfigFlags flags = io.ConfigFlags;
        io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        io.AddKeyEvent(ImGuiKey_Escape, true);
        draw_frame(editor, workspace, scope);
        io.AddKeyEvent(ImGuiKey_Escape, false);
        draw_frame(editor, workspace, scope);
        io.ConfigFlags = flags;
    }

    /// <summary>
    /// Closes the menus a click left open (a disabled item presses nothing, so its menu stays up) with Escape, as a
    /// user would; a dialog an item opened stays.
    /// </summary>
    void close_menus(editor_test::headless_editor &editor, editor_workspace &workspace, imgui_frame_scope &scope) {
        const ImGuiContext &imgui = *ImGui::GetCurrentContext();
        for (int level = 0; level < 4 && imgui.OpenPopupStack.Size > 0; ++level) {
            const ImGuiWindow *top = imgui.OpenPopupStack.back().Window;
            if (top == nullptr || (top->Flags & ImGuiWindowFlags_ChildMenu) == 0) {
                return;
            }
            press_escape(editor, workspace, scope);
        }
    }

    /// <summary>
    /// Opens a menu of the main menu bar the way keyboard navigation does, drawing the frames that takes, and returns
    /// its popup window, which holds what the last frame drew of it.
    /// </summary>
    [[nodiscard]] ImGuiWindow *open_menu(
      editor_test::headless_editor &editor,
      editor_workspace &workspace,
      imgui_frame_scope &scope,
      const char *menu
    ) {
        const ImGuiWindow *bar = ImGui::FindWindowByName("##MainMenuBar");
        REQUIRE(bar != nullptr);
        // BeginMenuBar pushes "##MenuBar" before the menus submit their headers.
        const ImGuiID menuBar = ImHashStr("##MenuBar", 0, bar->ID);
        ImGui::ActivateItemByID(ImHashStr(menu, 0, menuBar));
        draw_frame(editor, workspace, scope);
        draw_frame(editor, workspace, scope);
        ImGuiWindow *popup = ImGui::FindWindowByName("###Menu_00");
        REQUIRE(popup != nullptr);
        REQUIRE(popup->Active);
        return popup;
    }

    /// <summary>
    /// Opens a menu of the main menu bar and clicks one of its items the way keyboard navigation does, drawing the
    /// frames that takes.
    /// </summary>
    void click_menu(
      editor_test::headless_editor &editor,
      editor_workspace &workspace,
      imgui_frame_scope &scope,
      const char *menu,
      const char *item
    ) {
        ImGuiWindow *popup = open_menu(editor, workspace, scope, menu);
        ImGui::ActivateItemByID(popup->GetID(item));
        draw_frame(editor, workspace, scope);
        draw_frame(editor, workspace, scope);
        close_menus(editor, workspace, scope);
    }

    /// <summary>
    /// The vertices ImGui's text of 'text' takes: a quad for every character but the spaces.
    /// </summary>
    [[nodiscard]] usize glyph_vertices(std::string_view text) noexcept {
        usize count = 0;
        for (const char character : text) {
            count += character == ' ' ? 0 : 4;
        }
        return count;
    }

    /// <summary>
    /// The colour ImGui alone draws a disabled item's text in: the text colour with its alpha times DisabledAlpha,
    /// rounded to 8 bits as ImGui rounds it.
    /// </summary>
    [[nodiscard]] theme_colour faded_text(const kit::token_set &tokens) {
        theme_colour faded = tokens.colour(kit::colour_token::BODY_TEXT);
        const f32 alpha = static_cast<f32>(faded.a) / 255.0f * ImGui::GetStyle().DisabledAlpha;
        faded.a = static_cast<u8>(alpha * 255.0f + 0.5f);
        return faded;
    }

    /// <summary>
    /// Opens a menu of the main menu bar, then one of its submenus, and clicks an item of the submenu the way keyboard
    /// navigation does, drawing the frames that takes.
    /// </summary>
    void click_submenu(
      editor_test::headless_editor &editor,
      editor_workspace &workspace,
      imgui_frame_scope &scope,
      const char *menu,
      const char *submenu,
      const char *item
    ) {
        const ImGuiWindow *bar = ImGui::FindWindowByName("##MainMenuBar");
        REQUIRE(bar != nullptr);
        const ImGuiID menuBar = ImHashStr("##MenuBar", 0, bar->ID);
        ImGui::ActivateItemByID(ImHashStr(menu, 0, menuBar));
        draw_frame(editor, workspace, scope);
        draw_frame(editor, workspace, scope);
        ImGuiWindow *popup = ImGui::FindWindowByName("###Menu_00");
        REQUIRE(popup != nullptr);
        REQUIRE(popup->Active);
        ImGui::ActivateItemByID(popup->GetID(submenu));
        draw_frame(editor, workspace, scope);
        draw_frame(editor, workspace, scope);
        // A menu inside a menu is the next menu popup.
        ImGuiWindow *nested = ImGui::FindWindowByName("###Menu_01");
        REQUIRE(nested != nullptr);
        REQUIRE(nested->Active);
        ImGui::ActivateItemByID(nested->GetID(item));
        draw_frame(editor, workspace, scope);
        draw_frame(editor, workspace, scope);
    }

    /// <summary>
    /// Draws a frame of the workspace and tells whether a popup is open at its end (a modal that is not submitted in a
    /// frame does not stay open, so the check draws the workspace too).
    /// </summary>
    [[nodiscard]] bool popup_open(
      editor_test::headless_editor &editor,
      editor_workspace &workspace,
      imgui_frame_scope &scope,
      const char *name
    ) {
        workspace.update(editor.context());
        scope.begin_frame();
        bool open = false;
        {
            const editor_test::kit_frame frame(editor.context());
            workspace.draw(editor.context());
            open = ImGui::IsPopupOpen(name);
        }
        scope.end_frame();
        return open;
    }

    /// <summary>
    /// The window of a workspace dialog: the kit's modal of that key, opened at the workspace's id stack level (the
    /// fallback window's, where the workspace draws its dialogs), named "##Popup_<id>" as ImGui names a popup's window.
    /// </summary>
    [[nodiscard]] ImGuiWindow *dialog_window(const char *dialog) {
        const ImGuiWindow *host = ImGui::FindWindowByName("Debug##Default");
        REQUIRE(host != nullptr);
        const std::string name = std::format("##Popup_{:08x}", ImHashStr(dialog, 0, host->ID));
        ImGuiWindow *popup = ImGui::FindWindowByName(name.c_str());
        REQUIRE(popup != nullptr);
        return popup;
    }

    /// <summary>
    /// The ImGui id of an item of a workspace dialog: a button by its key in the dialog's row ("confirm",
    /// "alternative", "cancel"), a field by its hidden label ("##path" is the field "path").
    /// </summary>
    [[nodiscard]] ImGuiID dialog_item(const char *dialog, std::string_view key) {
        return dialog_window(dialog)->GetID(key.data(), key.data() + key.size());
    }

    /// <summary>
    /// Replaces the text of a dialog's field (by its key, "path") with 'text', and presses Enter in it when 'enter'
    /// (which commits the field and confirms the dialog), drawing the frames that takes. Without Enter the field is
    /// still being edited: its text is written when the edit ends.
    /// </summary>
    void type_into_dialog(
      editor_test::headless_editor &editor,
      editor_workspace &workspace,
      imgui_frame_scope &scope,
      const char *dialog,
      const char *field,
      const char *text,
      bool enter
    ) {
        ImGuiIO &io = ImGui::GetIO();
        const ImGuiID id = dialog_item(dialog, std::string("##") + field);
        ImGui::ActivateItemByID(id);
        draw_frame(editor, workspace, scope);
        draw_frame(editor, workspace, scope);
        REQUIRE(ImGui::GetActiveID() == id);
        io.AddKeyEvent(shortcut_modifier(), true);
        io.AddKeyEvent(ImGuiKey_A, true);
        draw_frame(editor, workspace, scope);
        io.AddKeyEvent(ImGuiKey_A, false);
        io.AddKeyEvent(shortcut_modifier(), false);
        io.AddInputCharactersUTF8(text);
        draw_frame(editor, workspace, scope);
        if (!enter) {
            return;
        }
        io.AddKeyEvent(ImGuiKey_Enter, true);
        draw_frame(editor, workspace, scope);
        io.AddKeyEvent(ImGuiKey_Enter, false);
        draw_frame(editor, workspace, scope);
    }

    /// <summary>
    /// Clicks a button of a dialog's row ("confirm", "alternative", "cancel") with the mouse: over it, down, up (a
    /// field still being edited ends its edit, and writes its text, when the button goes down), then away.
    /// </summary>
    void click_dialog_button(
      editor_test::headless_editor &editor,
      editor_workspace &workspace,
      imgui_frame_scope &scope,
      const char *dialog,
      const char *button
    ) {
        const kit::record_item *item = kit::current()->record().find_id(dialog_item(dialog, button));
        REQUIRE(item != nullptr);
        const math::vec2 centre = item->bounds.centre();
        scope.set_mouse(centre, false);
        draw_frame(editor, workspace, scope);
        draw_frame(editor, workspace, scope);
        scope.set_mouse(centre, true);
        draw_frame(editor, workspace, scope);
        scope.set_mouse(centre, false);
        draw_frame(editor, workspace, scope);
        scope.set_mouse(math::vec2(-FLT_MAX, -FLT_MAX), false);
        draw_frame(editor, workspace, scope);
    }

    /// <summary>
    /// The last frame's first record item of a kind with this text; nullptr when none.
    /// </summary>
    [[nodiscard]] const kit::record_item *find_text(kit::widget_kind kind, std::string_view text) {
        const kit::frame_record &record = kit::current()->record();
        for (const kit::record_item &item : record.items()) {
            if (item.kind == kind && record.text_of(item) == text) {
                return &item;
            }
        }
        return nullptr;
    }

    /// <summary>
    /// The items of the last frame with this key, in the order drawn; of one kind only when given one (a popup list's
    /// rows are LIST_ROWs keyed "row", as the panels' tree and list rows are keyed under their kinds of their own).
    /// </summary>
    [[nodiscard]] std::vector<const kit::record_item *> all_recorded(
      std::string_view key,
      std::optional<kit::widget_kind> kind = std::nullopt
    ) {
        const kit::frame_record &record = kit::current()->record();
        std::vector<const kit::record_item *> items = {};
        for (const kit::record_item &item : record.items()) {
            if (record.key_of(item) == key && (!kind.has_value() || item.kind == *kind)) {
                items.push_back(&item);
            }
        }
        return items;
    }

    /// <summary>
    /// The rows of the popup lists the last frame drew.
    /// </summary>
    [[nodiscard]] std::vector<const kit::record_item *> list_rows() {
        return all_recorded("row", kit::widget_kind::LIST_ROW);
    }

    void check_near(f32 actual, f32 expected, f32 tolerance) {
        CAPTURE(actual);
        CAPTURE(expected);
        CHECK(std::abs(actual - expected) <= tolerance);
    }

    /// <summary>
    /// A dock node's rectangle: where ImGui placed the node of a panel's window.
    /// </summary>
    [[nodiscard]] kit::rect node_rect(std::string_view panel) {
        const ImGuiWindow *window = panel_window(panel);
        REQUIRE(window != nullptr);
        REQUIRE(window->DockNode != nullptr);
        const ImGuiDockNode &node = *window->DockNode;
        return kit::rect::at(math::vec2(node.Pos.x, node.Pos.y), math::vec2(node.Size.x, node.Size.y));
    }

    /// <summary>
    /// True when a label reads in sentence case (04b 3.16.12): no word after the first starts with a capital, but for
    /// proper names, acronyms and key names.
    /// </summary>
    [[nodiscard]] bool sentence_case(std::string_view label) {
        constexpr std::array<std::string_view, 9> KEPT = {
            "Conjure", "AI", "Ctrl+S", "Ctrl+Z", "Ctrl+Y", "Del", "F5", "Shift+F5", "Conjure...",
        };
        usize start = label.find(' ');
        while (start != std::string_view::npos) {
            const usize end = label.find(' ', start + 1);
            const usize length = end == std::string_view::npos ? end : end - start - 1;
            const std::string_view word = label.substr(start + 1, length);
            const bool capital = !word.empty() && word.front() >= 'A' && word.front() <= 'Z';
            if (capital && std::find(KEPT.begin(), KEPT.end(), word) == KEPT.end()) {
                return false;
            }
            start = end;
        }
        return true;
    }

    /// <summary>
    /// A panel that opens another panel of its workspace while it draws (a button in a panel that shows a panel).
    /// </summary>
    class opening_panel final : public editor_panel {
        private:
            editor_workspace *mWorkspace = nullptr;

        public:
            explicit opening_panel(editor_workspace *workspace) :
                editor_panel("Opener"),
                mWorkspace(workspace) {}

            ~opening_panel() override = default;

        public:
            void draw_contents(editor_context &, kit::panel_shell &) override {
                (void) mWorkspace->open_panel("history");
                (void) mWorkspace->open_panel("profiler");
                (void) mWorkspace->open_panel("ai_session");
            }
    };

    void write_layout_file(const editor_test::headless_editor &editor, std::string_view text) {
        std::filesystem::create_directories(layout_path(editor).parent_path());
        std::ofstream file(layout_path(editor), std::ios::binary | std::ios::trunc);
        REQUIRE(file.is_open());
        file << text;
    }

    /*-----------------------------------------------------------------------*/
    // A plugin with an editor panel, as a static module of the editor's module manager: what a module built per
    // docs/handbook/module-system/creating-a-module.md registers, without a binary to build.

    constexpr std::string_view PLUGIN_NAME = "test.panel_plugin";
    constexpr std::string_view PLUGIN_PANEL = "test.panel_plugin.Tool";   // "<module>.<title>"

    /// <summary>
    /// How often the plugin's entry ran and how often its panel drew through each binary's draw function.
    /// </summary>
    struct plugin_probe {
        u32 loads = 0;
        u32 firstBinaryDraws = 0;
        u32 rebuiltBinaryDraws = 0;
    };

    [[nodiscard]] plugin_probe &probe() noexcept {
        static plugin_probe sProbe = {};
        return sProbe;
    }

    void draw_first_binary(void *imguiContext, void *userData) {
        (void) imguiContext;
        (void) userData;
        ++probe().firstBinaryDraws;
    }

    void draw_rebuilt_binary(void *imguiContext, void *userData) {
        (void) imguiContext;
        (void) userData;
        ++probe().rebuiltBinaryDraws;
    }

    /// <summary>
    /// Registers one panel, "Tool", open by default: its first load draws through draw_first_binary, every later load
    /// (a FULL reload of a rebuilt binary) through draw_rebuilt_binary.
    /// </summary>
    modules::module_entry_status plugin_entry(modules::module_context &context) {
        panel_desc desc = {};
        desc.title = "Tool";
        desc.draw = probe().loads == 0 ? &draw_first_binary : &draw_rebuilt_binary;
        desc.openByDefault = true;
        ++probe().loads;
        context.registrar().register_extension(desc);
        return modules::module_entry_status::OK;
    }

    // The manager keeps a pointer to the descriptor: a function-local static, conjure_static_module_panel_plugin().
    CONJURE_DECLARE_STATIC_MODULE(
      panel_plugin,
      R"({"schema": 1, "name": "test.panel_plugin", "version": "1.0.0", "kind": "plugin", "engine": "*"})",
      &plugin_entry
    )

    /// <summary>
    /// Registers the plugin with the editor's module manager (not loaded yet) and resets the probe.
    /// </summary>
    [[nodiscard]] modules::module_id add_plugin(editor_test::headless_editor &editor) {
        probe() = {};
        const core::result<modules::module_id> added = editor.context().modules()->add_static_module(
          conjure_static_module_panel_plugin()
        );
        CONJURE_REQUIRE_OK(added);
        return added.value();
    }

    /// <summary>
    /// The plugin's id now (an unload retires the one it had).
    /// </summary>
    [[nodiscard]] modules::module_id plugin_id(editor_test::headless_editor &editor) {
        return editor.context().modules()->registry().find(core::string_id(PLUGIN_NAME));
    }

    /// <summary>
    /// The plugin's panel is registered but not shown: no instance, or a hidden one.
    /// </summary>
    [[nodiscard]] bool plugin_panel_hidden(editor_workspace &workspace) {
        const editor_panel *panel = workspace.find_panel(PLUGIN_PANEL);
        return workspace.panels().find(PLUGIN_PANEL) != nullptr && (panel == nullptr || !panel->is_open());
    }
}

TEST_SUITE("editor/ui/editor_workspace") {

    /*===========================================================================*/
    /*===========================================================================*/
    // Panels

    TEST_CASE("editor_workspace - create_default_panels registers every built-in panel and opens the defaults") {
        editor_test::headless_editor editor = {};
        editor_workspace workspace = {};
        CHECK(workspace.open_panel_count() == 0);
        workspace.create_default_panels(editor.context());
        for (const char *name : {
          "viewport", "game", "hierarchy", "inspector", "project_settings", "assets", "persist", "console",
          "history", "profiler", "ai_session", "export", "theme_editor", "widget_gallery",
        }) {
            CHECK_MESSAGE(workspace.panels().find(name) != nullptr, name);
        }
        // The Widget gallery (04b 3.16.11) is listed in the Window menu and closed until opened there.
        REQUIRE(workspace.panels().find("widget_gallery") != nullptr);
        CHECK_FALSE(workspace.panels().find("widget_gallery")->openByDefault);
        CHECK(workspace.find_panel("widget_gallery") == nullptr);
        // The toolbar is a fixed strip now, not a panel; the Scene panel keeps its registry name.
        CHECK(workspace.panels().find("toolbar") == nullptr);
        REQUIRE(workspace.panels().find("viewport") != nullptr);
        CHECK(workspace.panels().find("viewport")->title == "Scene");
        // The Game, Project settings and Persist panels open with the Scene panel (3.14).
        for (const auto &[name, title] : {
          std::pair<const char *, std::string_view>{"game", "Game"},
          std::pair<const char *, std::string_view>{"project_settings", "Project settings"},
          std::pair<const char *, std::string_view>{"persist", "Persist"},
        }) {
            CAPTURE(name);
            REQUIRE(workspace.panels().find(name) != nullptr);
            CHECK(workspace.panels().find(name)->title == title);
            CHECK(workspace.panels().find(name)->openByDefault);
            REQUIRE(workspace.find_panel(name) != nullptr);
            CHECK(workspace.find_panel(name)->window_name() == std::string(title) + "###" + name);
        }
        CHECK(workspace.open_panel_count() == default_open_count(workspace));
        CHECK(workspace.instance_count() == default_open_count(workspace));
        const usize opened = workspace.open_panel_count();
        CHECK(workspace.find_panel("hierarchy") != nullptr);
        CHECK(workspace.find_panel("history") == nullptr);
        CHECK(workspace.open_panel("history"));
        REQUIRE(workspace.find_panel("history") != nullptr);
        CHECK(workspace.find_panel("history")->window_name() == "History###history");
        CHECK(workspace.open_panel_count() == opened + 1);
        CHECK_FALSE(workspace.open_panel("no_such_panel"));
        CHECK(workspace.close_panel("history"));
        CHECK_FALSE(workspace.close_panel("history"));
        CHECK(workspace.open_panel_count() == opened);
        // Hiding keeps the instance; re-opening flips its flag.
        workspace.find_panel("console")->set_open(false);
        CHECK(workspace.open_panel_count() == opened - 1);
        CHECK(workspace.instance_count() == opened);
        CHECK(workspace.open_panel("console"));
        CHECK(workspace.find_panel("console")->is_open());
    }

    TEST_CASE("editor_workspace - draws the dockspace, the bars and the default panels for several frames") {
        editor_test::headless_editor editor = {};
        (void) editor.create_entity("Drawn");
        editor_workspace workspace = {};
        workspace.create_default_panels(editor.context());
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        for (int frame = 0; frame < 3; ++frame) {
            draw_frame(editor, workspace, scope);
        }
        CHECK(workspace.frames_drawn() == 3);
        CHECK(workspace.open_panel_count() == default_open_count(workspace));
        CHECK(ImGui::FindWindowByName(toolbar_panel::WINDOW_NAME) != nullptr);
        CHECK(ImGui::FindWindowByName(status_bar::WINDOW_NAME) != nullptr);
        CHECK(ImGui::FindWindowByName(start_screen::WINDOW_NAME) == nullptr);
        // The workspace refreshed the status bar (the scene segment is filled). The test editor runs no protocol
        // server and has no agent, so no AI segment appears at all (3.16.12), not even "AI off".
        CHECK_FALSE(workspace.status().segment(status_segment::SCENE).empty());
        CHECK(workspace.status().segment(status_segment::AI_PORT).empty());
        CHECK(workspace.status().segment(status_segment::AI_STATE).empty());
        // Drawing outside a frame is a no-op.
        workspace.draw(editor.context());
        CHECK(workspace.frames_drawn() == 3);
    }

    TEST_CASE("editor_workspace - every optional panel draws inside the workspace for several frames") {
        editor_test::headless_editor editor = {};
        (void) editor.create_entity("Drawn");
        for (const char *name : {"history", "profiler", "ai_session", "export"}) {
            SUBCASE(name) {
                editor_workspace workspace = {};
                workspace.create_default_panels(editor.context());
                REQUIRE(workspace.open_panel(name));
                imgui_frame_scope scope{};
                editor_test::ui_kit uiKit;
                for (int frame = 0; frame < 3; ++frame) {
                    draw_frame(editor, workspace, scope);
                }
                CHECK(workspace.frames_drawn() == 3);
                CHECK(workspace.open_panel_count() == default_open_count(workspace) + 1);
                CHECK(panel_window(name) != nullptr);
            }
        }
    }

    TEST_CASE("regression - opening panels while the panels draw neither crashes nor skips them") {
        editor_test::headless_editor editor = {};
        editor_workspace workspace = {};
        workspace.create_default_panels(editor.context());
        panel_descriptor descriptor = {};
        descriptor.name = "opener";
        descriptor.title = "Opener";
        editor_workspace *self = &workspace;
        descriptor.create = [self]() -> std::unique_ptr<editor_panel> {
            return std::make_unique<opening_panel>(self);
        };
        workspace.panels().add(std::move(descriptor));
        REQUIRE(workspace.open_panel("opener"));
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        // The opener draws last and appends three instances: the vector grows while the loop walks it.
        draw_frame(editor, workspace, scope);
        CHECK(workspace.find_panel("history") != nullptr);
        CHECK(workspace.find_panel("ai_session") != nullptr);
        // The panels opened during the loop were drawn in the same frame.
        CHECK(panel_window("history") != nullptr);
        CHECK(panel_window("profiler") != nullptr);
        CHECK(panel_window("ai_session") != nullptr);
        draw_frame(editor, workspace, scope);
        CHECK(workspace.frames_drawn() == 2);
    }

    TEST_CASE("editor_workspace - module panels follow the consumer") {
        editor_test::headless_editor editor = {};
        editor_workspace workspace = {};
        workspace.create_default_panels(editor.context());
        const usize registered = workspace.panels().size();
        CHECK(workspace.drawers().module_drawers() == nullptr);
        // No module of the test project provides a panel: syncing adds and removes nothing.
        workspace.sync_module_panels(editor.context());
        workspace.sync_module_panels(editor.context());
        CHECK(workspace.panels().size() == registered);
        CHECK(workspace.drawers().drawer(core::reflect::field_kind::F32));
        // The inspector's drawers look up the consumer's module drawers (kit_drawer_desc, 04b 3.16.9).
        CHECK(workspace.drawers().module_drawers() == &editor.context().module_consumer());
    }

    TEST_CASE("editor_workspace - a module's panel is added and shown when it loads and removed when it unloads") {
        editor_test::headless_editor editor = {};
        editor_workspace workspace = {};
        workspace.create_default_panels(editor.context());
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        draw_frame(editor, workspace, scope);
        const usize builtIn = workspace.panels().size();
        const usize instances = workspace.instance_count();
        modules::module_manager &manager = *editor.context().modules();
        CONJURE_REQUIRE_OK(manager.load(add_plugin(editor)));
        draw_frame(editor, workspace, scope);
        draw_frame(editor, workspace, scope);
        // Registered as "<module>.<title>", owned by the module and shown, as its openByDefault says.
        const panel_descriptor *descriptor = workspace.panels().find(PLUGIN_PANEL);
        REQUIRE(descriptor != nullptr);
        CHECK(descriptor->owner == PLUGIN_NAME);
        CHECK(descriptor->title == "Tool");
        CHECK(workspace.panels().size() == builtIn + 1);
        REQUIRE(workspace.find_panel(PLUGIN_PANEL) != nullptr);
        CHECK(workspace.find_panel(PLUGIN_PANEL)->is_open());
        CHECK(workspace.find_panel(PLUGIN_PANEL)->window_name() == "Tool###test.panel_plugin.Tool");
        CHECK(probe().firstBinaryDraws > 0);
        // Syncing again with no module coming or going changes nothing.
        workspace.sync_module_panels(editor.context());
        CHECK(workspace.panels().size() == builtIn + 1);
        CHECK(workspace.instance_count() == instances + 1);

        // The module leaves: its descriptor and its instance go with it, the built-in panels stay.
        CONJURE_REQUIRE_OK(manager.unload(plugin_id(editor)));
        const u32 draws = probe().firstBinaryDraws;
        draw_frame(editor, workspace, scope);
        CHECK(workspace.panels().find(PLUGIN_PANEL) == nullptr);
        CHECK(workspace.find_panel(PLUGIN_PANEL) == nullptr);
        CHECK(workspace.panels().size() == builtIn);
        CHECK(workspace.instance_count() == instances);
        CHECK_FALSE(workspace.open_panel(PLUGIN_PANEL));
        CHECK(probe().firstBinaryDraws == draws);
    }

    TEST_CASE("regression - code sweep F116 a module panel draws through the binary its FULL reload loaded") {
        editor_test::headless_editor editor = {};
        editor_workspace workspace = {};
        workspace.create_default_panels(editor.context());
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        modules::module_manager &manager = *editor.context().modules();
        CONJURE_REQUIRE_OK(manager.load(add_plugin(editor)));
        draw_frame(editor, workspace, scope);
        draw_frame(editor, workspace, scope);
        REQUIRE(workspace.find_panel(PLUGIN_PANEL) != nullptr);
        REQUIRE(probe().firstBinaryDraws > 0);
        const usize registered = workspace.panels().size();

        // A FULL reload detaches the module, unloads its binary and attaches the rebuilt one in one call, between
        // two frames: the panel keeps its owner and title, but its draw function is the new binary's. Here the
        // reload lands after update() and before draw(), so draw() alone has to notice it.
        CONJURE_REQUIRE_OK(manager.reload(plugin_id(editor), modules::reload_scope::FULL));
        REQUIRE(probe().loads == 2);
        const u32 firstDraws = probe().firstBinaryDraws;
        scope.begin_frame();
        {
            const editor_test::kit_frame frame(editor.context());
            workspace.draw(editor.context());
        }
        scope.end_frame();
        draw_frame(editor, workspace, scope);
        CHECK(probe().firstBinaryDraws == firstDraws);
        CHECK(probe().rebuiltBinaryDraws > 0);
        CHECK(workspace.panels().size() == registered);
        REQUIRE(workspace.find_panel(PLUGIN_PANEL) != nullptr);
        CHECK(workspace.find_panel(PLUGIN_PANEL)->is_open());

        // Made again from its descriptor, the panel still draws through the new binary.
        CHECK(workspace.close_panel(PLUGIN_PANEL));
        REQUIRE(workspace.open_panel(PLUGIN_PANEL));
        const u32 rebuiltDraws = probe().rebuiltBinaryDraws;
        draw_frame(editor, workspace, scope);
        CHECK(probe().firstBinaryDraws == firstDraws);
        CHECK(probe().rebuiltBinaryDraws > rebuiltDraws);

        // A panel hidden before a reload stays hidden after it.
        workspace.find_panel(PLUGIN_PANEL)->set_open(false);
        CONJURE_REQUIRE_OK(manager.reload(plugin_id(editor), modules::reload_scope::FULL));
        draw_frame(editor, workspace, scope);
        CHECK(plugin_panel_hidden(workspace));
    }

    TEST_CASE("editor_workspace - the toolbar's tool, pivot and snap controls drive the Scene panel's gizmo") {
        editor_test::headless_editor editor = {};
        editor_workspace workspace = {};
        workspace.create_default_panels(editor.context());
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        draw_frame(editor, workspace, scope);
        draw_frame(editor, workspace, scope);
        viewport_panel *scene = dynamic_cast<viewport_panel *>(workspace.find_panel("viewport"));
        REQUIRE(scene != nullptr);
        CHECK(scene->gizmo().operation() == gizmo_operation::TRANSLATE);
        CHECK(scene->gizmo().space() == gizmo_space::WORLD);
        CHECK_FALSE(scene->gizmo().snap_enabled());
        // Each control clicked the way keyboard navigation does: activated now, pressed in the next frame. The
        // toolbar draws with the kit: its controls are found in the kit's frame record by their keys.
        for (const std::string_view key : {
          toolbar_panel::TOOL_KEYS[1], toolbar_panel::PIVOT_KEY, toolbar_panel::SNAP_KEY,
        }) {
            const kit::record_item *control = uiKit.kit().record().find(key);
            REQUIRE(control != nullptr);
            ImGui::ActivateItemByID(control->id);
            draw_frame(editor, workspace, scope);
            draw_frame(editor, workspace, scope);
        }
        CHECK(scene->gizmo().operation() == gizmo_operation::ROTATE);
        CHECK(scene->gizmo().space() == gizmo_space::LOCAL);
        CHECK(scene->gizmo().snap_enabled());
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Default layout (3.14)

    TEST_CASE("editor_workspace - the first frame without a layout file docks every default panel as 3.14 draws it") {
        editor_test::headless_editor editor = {};
        editor_workspace workspace = {};
        set_up(editor, workspace);
        imgui_frame_scope scope(math::vec2(1280.0f, 720.0f));
        editor_test::ui_kit uiKit;
        for (int frame = 0; frame < 3; ++frame) {
            draw_frame(editor, workspace, scope);
        }
        CHECK(workspace.default_layouts_built() == 1);
        CHECK_FALSE(workspace.default_layout_pending());
        // The kit's bars: the menu bar (26 and its edge), the toolbar (40 and its edge), the status bar (24).
        const f32 above = kit::menu_bar_height(uiKit.kit().tokens()) + toolbar_panel::height();
        const f32 below = status_bar::height();
        CHECK(above == doctest::Approx(68.0f));

        // The dockspace fills the work area between the menu bar and toolbar above and the status bar below.
        const ImGuiDockNode *root = ImGui::DockBuilderGetNode(static_cast<ImGuiID>(editor_workspace::dockspace_id()));
        REQUIRE(root != nullptr);
        check_near(root->Pos.y, above, 0.5f);
        check_near(root->Size.y, 720.0f - above - below, 0.5f);
        check_near(root->Size.x, 1280.0f, 0.5f);

        // Left: Hierarchy, 262 px.
        const ImGuiWindow *hierarchy = panel_window("hierarchy");
        REQUIRE(hierarchy != nullptr);
        REQUIRE(hierarchy->DockNode != nullptr);
        check_near(hierarchy->DockNode->Pos.x, 0.0f, 0.5f);
        check_near(hierarchy->DockNode->Size.x, DEFAULT_LEFT_WIDTH, 2.0f);
        check_near(hierarchy->DockNode->Pos.y, above, 0.5f);

        // Right: Inspector and Project settings as tabs, 340 px, the Inspector shown.
        const ImGuiWindow *inspector = panel_window("inspector");
        const ImGuiWindow *settings = panel_window("project_settings");
        REQUIRE(inspector != nullptr);
        REQUIRE(inspector->DockNode != nullptr);
        check_near(inspector->DockNode->Size.x, DEFAULT_RIGHT_WIDTH, 2.0f);
        check_near(inspector->DockNode->Pos.x + inspector->DockNode->Size.x, 1280.0f, 0.5f);
        if (settings != nullptr) {
            CHECK(settings->DockNode == inspector->DockNode);
        }
        CHECK(inspector->DockNode->VisibleWindow == inspector);

        // Centre: Scene and Game as tabs in the central node, the Scene shown first.
        const ImGuiWindow *scene = panel_window("viewport");
        REQUIRE(scene != nullptr);
        REQUIRE(scene->DockNode != nullptr);
        CHECK(scene->DockNode->IsCentralNode());
        CHECK(scene->DockNode->VisibleWindow == scene);
        if (const ImGuiWindow *game = panel_window("game"); game != nullptr) {
            CHECK(game->DockNode == scene->DockNode);
            REQUIRE(scene->DockNode->TabBar != nullptr);
            REQUIRE(scene->DockNode->TabBar->Tabs.Size >= 2);
            CHECK(scene->DockNode->TabBar->Tabs[0].Window == scene);
        }
        check_near(scene->DockNode->Pos.x, DEFAULT_LEFT_WIDTH + 2.0f, 3.0f);

        // Bottom: 236 px across the whole width, split 59 / 41 into Assets (with Persist, Profiler, History) and
        // Console (with AI session).
        const ImGuiWindow *assets = panel_window("assets");
        const ImGuiWindow *console = panel_window("console");
        REQUIRE(assets != nullptr);
        REQUIRE(console != nullptr);
        REQUIRE(assets->DockNode != nullptr);
        REQUIRE(console->DockNode != nullptr);
        check_near(assets->DockNode->Size.y, DEFAULT_BOTTOM_HEIGHT, 2.0f);
        check_near(assets->DockNode->Pos.y + assets->DockNode->Size.y, 720.0f - below, 0.5f);
        check_near(assets->DockNode->Pos.x, 0.0f, 0.5f);
        check_near(console->DockNode->Pos.y, assets->DockNode->Pos.y, 0.5f);
        check_near(console->DockNode->Pos.x + console->DockNode->Size.x, 1280.0f, 0.5f);
        const f32 share = assets->DockNode->Size.x / (assets->DockNode->Size.x + console->DockNode->Size.x);
        check_near(share, DEFAULT_BOTTOM_LEFT_SHARE, 0.01f);

        // Panels that are closed (or do not exist yet) are docked by name: they open in their region.
        const ImGuiWindowSettings *history = ImGui::FindWindowSettingsByID(ImHashStr("###history"));
        REQUIRE(history != nullptr);
        CHECK(history->DockId == assets->DockNode->ID);
        const ImGuiWindowSettings *persist = ImGui::FindWindowSettingsByID(ImHashStr("###persist"));
        REQUIRE(persist != nullptr);
        CHECK(persist->DockId == assets->DockNode->ID);
        // The Persist panel is open by default: a tab behind Assets, which stays the one shown.
        REQUIRE(panel_window("persist") != nullptr);
        CHECK(panel_window("persist")->DockNode == assets->DockNode);
        CHECK(assets->DockNode->VisibleWindow == assets);
        const ImGuiWindowSettings *aiSession = ImGui::FindWindowSettingsByID(ImHashStr("###ai_session"));
        REQUIRE(aiSession != nullptr);
        CHECK(aiSession->DockId == console->DockNode->ID);
        REQUIRE(workspace.open_panel("history"));
        draw_frame(editor, workspace, scope);
        draw_frame(editor, workspace, scope);
        REQUIRE(panel_window("history") != nullptr);
        CHECK(panel_window("history")->DockNode == assets->DockNode);
    }

    TEST_CASE("editor_workspace - the default layout's regions are 3.16.3's to the pixel at 1600 x 867") {
        // The phase 2 checkpoint measured the Inspector 341 wide with its splitter at x 1258, the bottom row 237 tall
        // from y 606 and its split at x 943 (3.16.3: 340 from x 1260, the splitter at 1259; 236 from y 607; 946): the
        // ratios assumed a 2 px splitter where the kit's is 1 px, and the bottom share was 0.59 where the mockup's grid
        // is 1.45fr 1fr.
        editor_test::headless_editor editor = {};
        editor_workspace workspace = {};
        set_up(editor, workspace);
        imgui_frame_scope scope(math::vec2(1600.0f, 867.0f));
        editor_test::ui_kit uiKit;
        // The dock chrome, which records the bars, needs the chrome font the kit bakes with the fonts.
        testing::temp_directory fonts = {};
        uiKit.load_fonts(fonts.path());
        for (int frame = 0; frame < 3; ++frame) {
            draw_frame(editor, workspace, scope);
        }
        REQUIRE(workspace.default_layouts_built() == 1);
        REQUIRE(ImGui::GetStyle().DockingSeparatorSize == 1.0f);
        using kit::rect;
        CHECK(node_rect("hierarchy") == rect::at(math::vec2(0.0f, 68.0f), math::vec2(262.0f, 538.0f)));
        CHECK(node_rect("viewport") == rect::at(math::vec2(263.0f, 68.0f), math::vec2(996.0f, 538.0f)));
        CHECK(node_rect("inspector") == rect::at(math::vec2(1260.0f, 68.0f), math::vec2(340.0f, 538.0f)));
        CHECK(node_rect("assets") == rect::at(math::vec2(0.0f, 607.0f), math::vec2(946.0f, 236.0f)));
        CHECK(node_rect("console") == rect::at(math::vec2(947.0f, 607.0f), math::vec2(653.0f, 236.0f)));
        // The frame record's bars: the Hierarchy's header and the Console's (each alone in its node) span their
        // nodes, 28 tall; the Scene, Inspector and Assets tabs start at their nodes' corners.
        const kit::frame_record &record = uiKit.kit().record();
        REQUIRE(record.find("hierarchy") != nullptr);
        REQUIRE(record.find("console") != nullptr);
        REQUIRE(record.find("viewport") != nullptr);
        REQUIRE(record.find("inspector") != nullptr);
        REQUIRE(record.find("assets") != nullptr);
        CHECK(record.find("hierarchy")->bounds == rect::at(math::vec2(0.0f, 68.0f), math::vec2(262.0f, 28.0f)));
        CHECK(record.find("console")->bounds == rect::at(math::vec2(947.0f, 607.0f), math::vec2(653.0f, 28.0f)));
        CHECK(record.find("viewport")->bounds.min == math::vec2(263.0f, 68.0f));
        CHECK(record.find("inspector")->bounds.min == math::vec2(1260.0f, 68.0f));
        CHECK(record.find("assets")->bounds.min == math::vec2(0.0f, 607.0f));
    }

    TEST_CASE("editor_workspace - at 125 % the regions are 3.16.3's times the scale, rounded as the kit rounds them") {
        // 2000 x 1084, the 1600 x 867 client area at 125 %: the bars above are 34 (33 and its edge) and 51 (50 and
        // its edge), the status bar 30, so the work area is 2000 x 969 from y 85; the regions are 328 (327.5
        // rounded), 425 and 295, the bottom row split 1183 of 1999.
        editor_test::headless_editor editor = {};
        editor_workspace workspace = {};
        set_up(editor, workspace);
        imgui_frame_scope scope(math::vec2(2000.0f, 1084.0f));
        editor_test::ui_kit uiKit;
        testing::temp_directory fonts = {};
        uiKit.load_fonts(fonts.path());
        const theme *midnight = find_builtin_theme("Midnight");
        REQUIRE(midnight != nullptr);
        uiKit.kit().apply_theme(*midnight, 1.25f);
        REQUIRE(uiKit.kit().tokens().scale == doctest::Approx(1.25f));
        for (int frame = 0; frame < 3; ++frame) {
            draw_frame(editor, workspace, scope);
        }
        REQUIRE(workspace.default_layouts_built() == 1);
        REQUIRE(kit::menu_bar_height(uiKit.kit().tokens()) + toolbar_panel::height() == 85.0f);
        REQUIRE(status_bar::height() == 30.0f);
        using kit::rect;
        CHECK(node_rect("hierarchy") == rect::at(math::vec2(0.0f, 85.0f), math::vec2(328.0f, 673.0f)));
        CHECK(node_rect("viewport") == rect::at(math::vec2(329.0f, 85.0f), math::vec2(1245.0f, 673.0f)));
        CHECK(node_rect("inspector") == rect::at(math::vec2(1575.0f, 85.0f), math::vec2(425.0f, 673.0f)));
        CHECK(node_rect("assets") == rect::at(math::vec2(0.0f, 759.0f), math::vec2(1183.0f, 295.0f)));
        CHECK(node_rect("console") == rect::at(math::vec2(1184.0f, 759.0f), math::vec2(816.0f, 295.0f)));
        const kit::frame_record &record = uiKit.kit().record();
        REQUIRE(record.find("hierarchy") != nullptr);
        CHECK(record.find("hierarchy")->bounds == rect::at(math::vec2(0.0f, 85.0f), math::vec2(328.0f, 35.0f)));
        REQUIRE(record.find("inspector") != nullptr);
        CHECK(record.find("inspector")->bounds.min == math::vec2(1575.0f, 85.0f));
    }

    TEST_CASE("editor_workspace - the default layout waits while the display is degenerate") {
        editor_test::headless_editor editor = {};
        editor_workspace workspace = {};
        set_up(editor, workspace);
        // The engine's ImGui display is 1x1 until the window reports its size.
        imgui_frame_scope scope(math::vec2(1.0f, 1.0f));
        editor_test::ui_kit uiKit;
        draw_frame(editor, workspace, scope);
        draw_frame(editor, workspace, scope);
        CHECK(workspace.default_layout_pending());
        CHECK(workspace.default_layouts_built() == 0);
        CHECK_FALSE(std::filesystem::exists(layout_path(editor)));
        scope.set_display_size(math::vec2(1280.0f, 720.0f));
        draw_frame(editor, workspace, scope);
        draw_frame(editor, workspace, scope);
        CHECK_FALSE(workspace.default_layout_pending());
        CHECK(workspace.default_layouts_built() == 1);
        REQUIRE(panel_window("hierarchy") != nullptr);
        REQUIRE(panel_window("hierarchy")->DockNode != nullptr);
        check_near(panel_window("hierarchy")->DockNode->Size.x, DEFAULT_LEFT_WIDTH, 2.0f);
    }

    TEST_CASE("editor_workspace - a small window keeps a centre between the columns") {
        editor_test::headless_editor editor = {};
        editor_workspace workspace = {};
        set_up(editor, workspace);
        imgui_frame_scope scope(math::vec2(640.0f, 400.0f));
        editor_test::ui_kit uiKit;
        for (int frame = 0; frame < 3; ++frame) {
            draw_frame(editor, workspace, scope);
        }
        const ImGuiWindow *scene = panel_window("viewport");
        REQUIRE(scene != nullptr);
        REQUIRE(scene->DockNode != nullptr);
        CHECK(scene->DockNode->Size.x > 64.0f);
        CHECK(scene->DockNode->Size.y > 32.0f);
        // The bottom row takes its largest share, 60 % of the work area the kit's bars leave: 400 less the menu bar
        // (27), the toolbar (41) and the status bar (24).
        const f32 work = 400.0f - kit::menu_bar_height(uiKit.kit().tokens()) - toolbar_panel::height() -
          status_bar::height();
        const ImGuiWindow *assets = panel_window("assets");
        REQUIRE(assets != nullptr);
        REQUIRE(assets->DockNode != nullptr);
        check_near(assets->DockNode->Size.y, 0.6f * work, 1.0f);
    }

    TEST_CASE("regression - a layout saved while the default layout waits for a display writes nothing") {
        editor_test::headless_editor editor = {};
        {
            // A minimised window: the display stays 1x1, and ImGui asks for a save soon after anything changes.
            imgui_frame_scope scope(math::vec2(1.0f, 1.0f));
            editor_test::ui_kit uiKit;
            ImGui::GetIO().IniSavingRate = 0.001f;
            editor_workspace workspace = {};
            set_up(editor, workspace);
            for (int frame = 0; frame < 3; ++frame) {
                draw_frame(editor, workspace, scope);
            }
            REQUIRE(workspace.default_layout_pending());
            // The dockspace node exists, empty, with the panels floating beside it: a file holding that would make
            // the next session skip the default layout.
            REQUIRE(ImGui::DockBuilderGetNode(static_cast<ImGuiID>(editor_workspace::dockspace_id())) != nullptr);
            CONJURE_CHECK_OK(workspace.save_layout(editor.context()));
            CHECK_FALSE(ImGui::GetIO().WantSaveIniSettings);
            CHECK_FALSE(std::filesystem::exists(layout_path(editor)));
        }
        // The next session, with a window that has a size, builds the default.
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        editor_workspace next = {};
        set_up(editor, next);
        draw_frame(editor, next, scope);
        CHECK(next.default_layouts_built() == 1);
        CHECK(std::filesystem::is_regular_file(layout_path(editor)));
    }

    TEST_CASE("editor_workspace - the default layout scales its sizes with the kit's scale") {
        editor_test::headless_editor editor = {};
        editor_workspace workspace = {};
        set_up(editor, workspace);
        // Large enough that no column reaches its 40 % cap at twice the size.
        imgui_frame_scope scope(math::vec2(2560.0f, 1440.0f));
        editor_test::ui_kit uiKit;
        // The UI scale at 200 %: the kit draws the tabs, headers and bars twice as large, and the regions follow,
        // whatever the size of ImGui's own font (the unmigrated panels' text ignores the UI scale, 3.16.2).
        const theme *midnight = find_builtin_theme("Midnight");
        REQUIRE(midnight != nullptr);
        uiKit.kit().apply_theme(*midnight, 2.0f);
        REQUIRE(uiKit.kit().tokens().scale == doctest::Approx(2.0f));
        for (int frame = 0; frame < 3; ++frame) {
            draw_frame(editor, workspace, scope);
        }
        REQUIRE(workspace.default_layouts_built() == 1);
        const ImGuiWindow *hierarchy = panel_window("hierarchy");
        const ImGuiWindow *inspector = panel_window("inspector");
        const ImGuiWindow *assets = panel_window("assets");
        REQUIRE(hierarchy != nullptr);
        REQUIRE(inspector != nullptr);
        REQUIRE(assets != nullptr);
        REQUIRE(hierarchy->DockNode != nullptr);
        REQUIRE(inspector->DockNode != nullptr);
        REQUIRE(assets->DockNode != nullptr);
        check_near(hierarchy->DockNode->Size.x, 2.0f * DEFAULT_LEFT_WIDTH, 3.0f);
        check_near(inspector->DockNode->Size.x, 2.0f * DEFAULT_RIGHT_WIDTH, 3.0f);
        check_near(assets->DockNode->Size.y, 2.0f * DEFAULT_BOTTOM_HEIGHT, 3.0f);
    }

    TEST_CASE("editor_workspace - Reset layout rebuilds the default, restores the default panels and saves it") {
        editor_test::headless_editor editor = {};
        editor_workspace workspace = {};
        set_up(editor, workspace);
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        draw_frame(editor, workspace, scope);
        draw_frame(editor, workspace, scope);
        REQUIRE(workspace.default_layouts_built() == 1);
        // The user undocks the Hierarchy, hides the Console and opens the History.
        ImGui::DockBuilderDockWindow("###hierarchy", 0);
        workspace.find_panel("console")->set_open(false);
        REQUIRE(workspace.open_panel("history"));
        draw_frame(editor, workspace, scope);
        draw_frame(editor, workspace, scope);
        REQUIRE(panel_window("hierarchy") != nullptr);
        CHECK(panel_window("hierarchy")->DockNode == nullptr);

        workspace.request_layout_reset();
        CHECK(workspace.layout_reset_pending());
        draw_frame(editor, workspace, scope);
        draw_frame(editor, workspace, scope);
        CHECK_FALSE(workspace.layout_reset_pending());
        CHECK(workspace.default_layouts_built() == 2);
        REQUIRE(panel_window("hierarchy")->DockNode != nullptr);
        check_near(panel_window("hierarchy")->DockNode->Size.x, DEFAULT_LEFT_WIDTH, 2.0f);
        CHECK(workspace.find_panel("console")->is_open());
        CHECK_FALSE(workspace.find_panel("history")->is_open());
        CHECK(workspace.open_panel_count() == default_open_count(workspace));
        // Saved at once.
        const std::string saved = editor_test::read_text_file(layout_path(editor));
        CHECK(saved.find("console=1") != std::string::npos);
        CHECK(saved.find("history=0") != std::string::npos);
    }

    TEST_CASE("editor_workspace - Reset layout brings the first opening's tab to the front of every region") {
        // The phase 3 checkpoint: after Reset layout the bottom-left node showed Persist, the panel shown last before
        // it, where the first opening shows Assets (its nodes' tab bars took the focused or the last tab added).
        editor_test::headless_editor editor = {};
        editor_workspace workspace = {};
        set_up(editor, workspace);
        imgui_frame_scope scope(math::vec2(1600.0f, 900.0f));
        editor_test::ui_kit uiKit;
        for (int frame = 0; frame < 4; ++frame) {
            draw_frame(editor, workspace, scope);
        }
        const std::array<std::string_view, 5> fronts = {"viewport", "hierarchy", "inspector", "assets", "console"};
        const auto in_front = [](std::string_view name) {
            const ImGuiWindow *window = panel_window(name);
            return window != nullptr && window->DockNode != nullptr && window->DockNode->VisibleWindow == window;
        };
        for (const std::string_view name : fronts) {
            CAPTURE(name);
            CHECK(in_front(name));
        }
        // The user brings other tabs forward in every region, Persist last (it keeps the focus).
        for (const std::string_view name : {"game", "project_settings", "ai_session", "history", "persist"}) {
            REQUIRE(workspace.show_panel(name));
            draw_frame(editor, workspace, scope);
            draw_frame(editor, workspace, scope);
        }
        REQUIRE(in_front("persist"));
        REQUIRE(in_front("game"));
        REQUIRE(in_front("project_settings"));
        REQUIRE(in_front("ai_session"));
        REQUIRE(ImGui::GetCurrentContext()->NavWindow == panel_window("persist"));

        workspace.request_layout_reset();
        for (int frame = 0; frame < 6; ++frame) {
            draw_frame(editor, workspace, scope);
        }
        REQUIRE(workspace.default_layouts_built() == 2);
        for (const std::string_view name : fronts) {
            CAPTURE(name);
            CHECK(in_front(name));
        }
        // The focus, which was on Persist, moved to Assets with its node's front tab.
        CHECK(ImGui::GetCurrentContext()->NavWindow == panel_window("assets"));
        // Persist is still open, behind Assets; the panels a reset closes are closed.
        CHECK(workspace.find_panel("persist")->is_open());
        CHECK_FALSE(in_front("persist"));
        CHECK_FALSE(workspace.find_panel("history")->is_open());
        CHECK_FALSE(workspace.find_panel("ai_session")->is_open());
        // It stays so: the tabs are not fought over in later frames, and a tab clicked forward stays in front.
        for (int frame = 0; frame < 4; ++frame) {
            draw_frame(editor, workspace, scope);
        }
        CHECK(in_front("assets"));
        REQUIRE(workspace.show_panel("persist"));
        draw_frame(editor, workspace, scope);
        draw_frame(editor, workspace, scope);
        CHECK(in_front("persist"));
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // The layout file

    TEST_CASE("editor_workspace - the layout and the open panels round trip through the project's layout file") {
        editor_test::headless_editor editor = {};
        {
            editor_workspace workspace = {};
            set_up(editor, workspace);
            CHECK(workspace.layout_file() == LAYOUT_FILE);
            imgui_frame_scope scope{};
            editor_test::ui_kit uiKit;
            draw_frame(editor, workspace, scope);
            // A default layout is written as soon as it is built.
            REQUIRE(std::filesystem::is_regular_file(layout_path(editor)));
            const std::string first = editor_test::read_text_file(layout_path(editor));
            CHECK(first.find("[Docking][Data]") != std::string::npos);
            CHECK(first.find("[ConjurePanels][Open]") != std::string::npos);
            CHECK(first.find("hierarchy=1") != std::string::npos);
            CHECK(first.find("history=0") != std::string::npos);
            workspace.find_panel("console")->set_open(false);
            REQUIRE(workspace.open_panel("history"));
            draw_frame(editor, workspace, scope);
            CONJURE_REQUIRE_OK(workspace.save_layout(editor.context()));
            const std::string second = editor_test::read_text_file(layout_path(editor));
            CHECK(second.find("console=0") != std::string::npos);
            CHECK(second.find("history=1") != std::string::npos);
            // The frame scope (the ImGui context) ends before the workspace: its shutdown hook tells the workspace.
        }
        // A new context, as after a restart of the editor.
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        editor_workspace reloaded = {};
        set_up(editor, reloaded);
        draw_frame(editor, reloaded, scope);
        draw_frame(editor, reloaded, scope);
        CHECK(reloaded.default_layouts_built() == 0);
        CHECK_FALSE(reloaded.default_layout_pending());
        REQUIRE(reloaded.find_panel("console") != nullptr);
        CHECK_FALSE(reloaded.find_panel("console")->is_open());
        REQUIRE(reloaded.find_panel("history") != nullptr);
        CHECK(reloaded.find_panel("history")->is_open());
        REQUIRE(panel_window("hierarchy") != nullptr);
        REQUIRE(panel_window("hierarchy")->DockNode != nullptr);
        check_near(panel_window("hierarchy")->DockNode->Size.x, DEFAULT_LEFT_WIDTH, 2.0f);
        CHECK(reloaded.frames_drawn() == 2);
    }

    TEST_CASE("editor_workspace - a layout file without the workspace's dockspace gets the default layout") {
        editor_test::headless_editor editor = {};
        std::filesystem::create_directories(layout_path(editor).parent_path());
        {
            std::ofstream file(layout_path(editor), std::ios::binary | std::ios::trunc);
            REQUIRE(file.is_open());
            file << "[Window][Debug##Default]\nPos=60,60\nSize=400,400\nCollapsed=0\n\n"
                    "[ConjurePanels][Open]\nhistory=1\nconsole=0\n\n";
        }
        editor_workspace workspace = {};
        set_up(editor, workspace);
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        draw_frame(editor, workspace, scope);
        draw_frame(editor, workspace, scope);
        CHECK(workspace.default_layouts_built() == 1);
        // The open panels the file names still apply.
        REQUIRE(workspace.find_panel("history") != nullptr);
        CHECK(workspace.find_panel("history")->is_open());
        CHECK_FALSE(workspace.find_panel("console")->is_open());
        REQUIRE(panel_window("history") != nullptr);
        CHECK(panel_window("history")->DockNode != nullptr);
    }

    TEST_CASE("editor_workspace - a layout file that cannot be read or written is a warning, not a failure") {
        editor_test::headless_editor editor = {};
        // A folder where the file should be: it can be neither read nor replaced.
        std::filesystem::create_directories(layout_path(editor));
        editor_workspace workspace = {};
        set_up(editor, workspace);
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        draw_frame(editor, workspace, scope);
        draw_frame(editor, workspace, scope);
        CHECK(workspace.default_layouts_built() == 1);
        CHECK(editor.log().contains(core::log_level::WARN, "could not be read"));
        CHECK(editor.log().contains(core::log_level::WARN, "could not be saved"));
        CHECK_FALSE(workspace.save_layout(editor.context()).has_value());
        CHECK(std::filesystem::is_directory(layout_path(editor)));
    }

    TEST_CASE("editor_workspace - a change to the layout is saved when ImGui asks for it") {
        editor_test::headless_editor editor = {};
        editor_workspace workspace = {};
        set_up(editor, workspace);
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        ImGui::GetIO().IniSavingRate = 0.001f;
        draw_frame(editor, workspace, scope);
        const std::string before = editor_test::read_text_file(layout_path(editor));
        CHECK(before.find("console=1") != std::string::npos);
        // Hiding a panel marks the layout dirty; the next frame ImGui sets WantSaveIniSettings and the workspace
        // writes.
        workspace.find_panel("console")->set_open(false);
        draw_frame(editor, workspace, scope);
        draw_frame(editor, workspace, scope);
        draw_frame(editor, workspace, scope);
        CHECK_FALSE(ImGui::GetIO().WantSaveIniSettings);
        const std::string after = editor_test::read_text_file(layout_path(editor));
        CHECK(after.find("console=0") != std::string::npos);
    }

    TEST_CASE("editor_workspace - a save with nothing changed leaves the layout file alone") {
        editor_test::headless_editor editor = {};
        editor_workspace workspace = {};
        set_up(editor, workspace);
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        draw_frame(editor, workspace, scope);
        REQUIRE(std::filesystem::is_regular_file(layout_path(editor)));
        // Something else writes the file; the workspace still holds the text it wrote last.
        write_layout_file(editor, "written by someone else\n");
        CONJURE_CHECK_OK(workspace.save_layout(editor.context()));
        CHECK(editor_test::read_text_file(layout_path(editor)) == "written by someone else\n");
        // A change is written.
        workspace.find_panel("console")->set_open(false);
        draw_frame(editor, workspace, scope);
        CONJURE_CHECK_OK(workspace.save_layout(editor.context()));
        CHECK(editor_test::read_text_file(layout_path(editor)).find("console=0") != std::string::npos);
    }

    TEST_CASE("editor_workspace - a module panel takes its open state from the layout file, which keeps it while the "
      "module is unloaded") {
        editor_test::headless_editor editor = {};
        // The plugin's panel opens by default; the file says it was closed.
        write_layout_file(editor, "[ConjurePanels][Open]\ntest.panel_plugin.Tool=0\n\n");
        modules::module_manager &manager = *editor.context().modules();
        const modules::module_id plugin = add_plugin(editor);
        bool loadFirst = false;
        SUBCASE("the module loads after the layout") {
            loadFirst = false;
        }
        SUBCASE("the module loads before the layout") {
            loadFirst = true;
        }
        CAPTURE(loadFirst);
        if (loadFirst) {
            CONJURE_REQUIRE_OK(manager.load(plugin));
        }
        editor_workspace workspace = {};
        set_up(editor, workspace);
        const usize builtIn = workspace.panels().size();
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        draw_frame(editor, workspace, scope);
        if (!loadFirst) {
            // Not loaded: nothing is registered, yet the default layout written at once keeps the panel's line.
            CHECK(workspace.panels().find(PLUGIN_PANEL) == nullptr);
            const std::string written = editor_test::read_text_file(layout_path(editor));
            CHECK(written.find("test.panel_plugin.Tool=0") != std::string::npos);
            CONJURE_REQUIRE_OK(manager.load(plugin));
        }
        draw_frame(editor, workspace, scope);
        draw_frame(editor, workspace, scope);
        CHECK(plugin_panel_hidden(workspace));
        CHECK(probe().firstBinaryDraws == 0);
        // Shown through the Window menu's path, it draws.
        REQUIRE(workspace.open_panel(PLUGIN_PANEL));
        draw_frame(editor, workspace, scope);
        CHECK(probe().firstBinaryDraws > 0);
        workspace.find_panel(PLUGIN_PANEL)->set_open(false);
        draw_frame(editor, workspace, scope);

        // Unloaded: the descriptor and the instance go, and a save still writes the panel's line.
        CONJURE_REQUIRE_OK(manager.unload(plugin_id(editor)));
        draw_frame(editor, workspace, scope);
        CHECK(workspace.panels().find(PLUGIN_PANEL) == nullptr);
        CHECK(workspace.find_panel(PLUGIN_PANEL) == nullptr);
        CHECK(workspace.panels().size() == builtIn);
        workspace.find_panel("console")->set_open(false);
        draw_frame(editor, workspace, scope);
        CONJURE_REQUIRE_OK(workspace.save_layout(editor.context()));
        const std::string saved = editor_test::read_text_file(layout_path(editor));
        CHECK(saved.find("console=0") != std::string::npos);
        CHECK(saved.find("test.panel_plugin.Tool=0") != std::string::npos);
    }

    TEST_CASE("regression - a module panel hidden before its module unloads stays hidden when the module loads again") {
        editor_test::headless_editor editor = {};
        write_layout_file(editor, "[ConjurePanels][Open]\ntest.panel_plugin.Tool=1\n\n");
        modules::module_manager &manager = *editor.context().modules();
        editor_workspace workspace = {};
        set_up(editor, workspace);
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        draw_frame(editor, workspace, scope);
        CONJURE_REQUIRE_OK(manager.load(add_plugin(editor)));
        draw_frame(editor, workspace, scope);
        REQUIRE(workspace.find_panel(PLUGIN_PANEL) != nullptr);
        REQUIRE(workspace.find_panel(PLUGIN_PANEL)->is_open());
        // The user hides it; the file follows.
        workspace.find_panel(PLUGIN_PANEL)->set_open(false);
        draw_frame(editor, workspace, scope);
        CONJURE_REQUIRE_OK(workspace.save_layout(editor.context()));
        CHECK(editor_test::read_text_file(layout_path(editor)).find("test.panel_plugin.Tool=0") != std::string::npos);

        // Unloaded, the panel keeps the state it had, not the one the file had when it was read.
        CONJURE_REQUIRE_OK(manager.unload(plugin_id(editor)));
        draw_frame(editor, workspace, scope);
        workspace.find_panel("console")->set_open(false);
        draw_frame(editor, workspace, scope);
        CONJURE_REQUIRE_OK(workspace.save_layout(editor.context()));
        const std::string saved = editor_test::read_text_file(layout_path(editor));
        CHECK(saved.find("test.panel_plugin.Tool=0") != std::string::npos);
        CHECK(saved.find("test.panel_plugin.Tool=1") == std::string::npos);

        // Loaded again, it stays hidden.
        CONJURE_REQUIRE_OK(manager.load(plugin_id(editor)));
        draw_frame(editor, workspace, scope);
        CHECK(plugin_panel_hidden(workspace));
    }

    TEST_CASE("editor_workspace - load_layout and save_layout need an ImGui context") {
        editor_test::headless_editor editor = {};
        editor_workspace workspace = {};
        set_up(editor, workspace);
        REQUIRE(ImGui::GetCurrentContext() == nullptr);
        CONJURE_CHECK_ERROR(workspace.load_layout(editor.context()), core::error_code::INVALID_STATE);
        CONJURE_CHECK_ERROR(workspace.save_layout(editor.context()), core::error_code::INVALID_STATE);
        // Without a layout file nothing is saved, and that is not a failure.
        editor_workspace memoryOnly = {};
        CONJURE_CHECK_OK(memoryOnly.save_layout(editor.context()));
    }

    TEST_CASE("editor_workspace - a workspace destroyed before its ImGui context leaves no settings handler behind") {
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        editor_test::headless_editor editor = {};
        {
            editor_workspace workspace = {};
            set_up(editor, workspace);
            draw_frame(editor, workspace, scope);
            CHECK(ImGui::FindSettingsHandler("ConjurePanels") != nullptr);
        }
        CHECK(ImGui::FindSettingsHandler("ConjurePanels") == nullptr);
        // Saving the context's settings now calls nothing of the dead workspace.
        usize size = 0;
        const char *text = ImGui::SaveIniSettingsToMemory(&size);
        CHECK(std::string_view(text, size).find("[ConjurePanels]") == std::string_view::npos);
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Menus, shortcuts, Save scene as

    TEST_CASE("regression - every menu request names a registered command and validates against its schema") {
        editor_test::headless_editor editor = {};
        const command_registry &registry = editor.context().registry();
        const std::vector<menu_request> requests = editor_workspace::menu_requests();
        REQUIRE(requests.size() == 14);
        bool newScene = false;
        bool listScenes = false;
        bool step = false;
        for (const menu_request &request : requests) {
            CAPTURE(request.command);
            const command_descriptor *descriptor = registry.find(request.command);
            REQUIRE(descriptor != nullptr);
            const compiled_schema *schema = registry.args_schema(request.command);
            REQUIRE(schema != nullptr);
            CONJURE_CHECK_OK(schema->validate(request.args.root(), "args"));
            if (request.command == "scene.new") {
                newScene = true;
                CHECK(request.args.root()["name"].as_string() == "Untitled");
                // The menu's request works end to end, not just on paper.
                const core::json::document made = editor.ok(request.command, request.args);
                CHECK(made.root()["name"].as_string() == "Untitled");
            }
            if (request.command == "project.list_scenes") {
                listScenes = true;
                (void) editor.ok(request.command, request.args);
            }
            if (request.command == "play.step") {
                // Play > Step steps one fixed update: no count, the command's default of 1.
                step = true;
                CHECK(request.args.root().is_object());
                CHECK(request.args.root().size() == 0);
            }
        }
        CHECK(newScene);
        CHECK(listScenes);
        CHECK(step);
    }

    TEST_CASE("regression - code sweep F089 Save scene and Save scene as do nothing while playing") {
        editor_test::headless_editor editor = {};
        (void) editor.create_entity("Kept");
        (void) editor.ok("scene.save");
        const std::filesystem::path file = editor.project_directory() / "assets" / "scenes" / "test.scene.json";
        const std::string saved = editor_test::read_text_file(file);
        editor_workspace workspace = {};
        workspace.create_default_panels(editor.context());

        (void) editor.ok("play.start");
        (void) editor.create_entity("Transient");
        // Ctrl+S and the menu items: no scene.save that would answer WRONG_PLAY_STATE, no dialog.
        workspace.request_save_scene(editor.context());
        workspace.request_save_scene_as(editor.context());
        CHECK_FALSE(workspace.save_as_pending());
        CHECK(editor_test::read_text_file(file) == saved);
        (void) editor.ok("play.pause");
        workspace.request_save_scene(editor.context());
        workspace.request_save_scene_as(editor.context());
        CHECK_FALSE(workspace.save_as_pending());
        CHECK(editor_test::read_text_file(file) == saved);
        // The scene.save a still-open dialog would send is refused by the command itself.
        CHECK_FALSE(workspace.save_scene_as(editor.context(), "scenes/played"));
        CHECK(workspace.save_as_error().find("WRONG_PLAY_STATE") != std::string::npos);
        CHECK_FALSE(std::filesystem::exists(file.parent_path() / "played.scene.json"));

        (void) editor.ok("play.stop");
        workspace.request_save_scene_as(editor.context());
        CHECK(workspace.save_as_pending());
        (void) editor.ok("entity.rename", core::json::object({{"entity", "Kept"}, {"name", "Renamed"}}));
        workspace.request_save_scene(editor.context());
        CHECK(editor_test::read_text_file(file) != saved);
    }

    TEST_CASE("regression - a scene made with New scene is saved through Save scene as") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("scene.new", core::json::object({{"name", "Untitled"}}));
        (void) editor.create_entity("Kept");
        CHECK(editor.context().scene_path().empty());
        editor_workspace workspace = {};
        workspace.create_default_panels(editor.context());
        CHECK_FALSE(workspace.save_as_pending());
        // Save scene (and Ctrl+S) on a scene without a path asks for one instead of failing.
        workspace.request_save_scene(editor.context());
        CHECK(workspace.save_as_pending());
        CHECK(workspace.save_as_path() == "scenes/Untitled");
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        for (int frame = 0; frame < 2; ++frame) {
            draw_frame(editor, workspace, scope);
        }
        // The modal stays up across frames until the user saves or cancels.
        CHECK(workspace.save_as_pending());
        scope.begin_frame();
        CHECK(ImGui::IsPopupOpen("save_scene_as"));
        scope.end_frame();
        CHECK_FALSE(workspace.save_scene_as(editor.context(), "   "));
        CHECK_FALSE(workspace.save_as_error().empty());
        CHECK(workspace.save_as_pending());
        REQUIRE(workspace.save_scene_as(editor.context(), "scenes/from_ui"));
        CHECK(workspace.save_as_error().empty());
        CHECK_FALSE(workspace.save_as_pending());
        CHECK(editor.context().scene_path() == "assets://scenes/from_ui.scene.json");
        const std::filesystem::path saved = editor.project_directory() / "assets" / "scenes" / "from_ui.scene.json";
        CHECK(std::filesystem::is_regular_file(saved));
        // The next frame closes the dialog; Save scene now saves in place.
        draw_frame(editor, workspace, scope);
        scope.begin_frame();
        CHECK_FALSE(ImGui::IsPopupOpen("save_scene_as"));
        scope.end_frame();
        workspace.request_save_scene(editor.context());
        CHECK_FALSE(workspace.save_as_pending());
        CHECK_FALSE(editor.context().scene_dirty());
    }

    TEST_CASE("regression - code sweep F187 editor_workspace asks about an untrusted project and Trust and open "
              "sends project.trust, then project.open") {
        editor_test::headless_editor editor = {};
        const std::filesystem::path other = editor.project_directory() / "downloaded";
        editor_test::write_project(other, "downloaded");
        editor_workspace workspace = {};
        workspace.create_default_panels(editor.context());
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        draw_frame(editor, workspace, scope);
        scope.begin_frame();
        CHECK_FALSE(ImGui::IsPopupOpen("trust_project"));
        scope.end_frame();
        // Nothing is asked: there is nothing to answer.
        CHECK_FALSE(workspace.answer_trust_prompt(editor.context(), true));
        CHECK_FALSE(workspace.answer_trust_prompt(editor.context(), false));

        // What a windowed session does when project.open (or --project) meets a project nobody answered for.
        editor.context().set_trust_prompt_enabled(true);
        CHECK(editor.fail(
          "project.open",
          core::json::object({{"path", other.generic_string()}})
        ) == protocol_error_code::PROJECT_NOT_TRUSTED);
        REQUIRE(editor.context().trust_prompt().has_value());
        for (int frame = 0; frame < 2; ++frame) {
            draw_frame(editor, workspace, scope);
        }
        // The question stays up across frames until somebody answers, and showing it answers nothing.
        scope.begin_frame();
        CHECK(ImGui::IsPopupOpen("trust_project"));
        scope.end_frame();
        CHECK_FALSE(editor.application().trust().is_trusted(other));
        CHECK(editor.context().project()->description().name == "editor_test");

        SUBCASE("Don't open closes the question and records nothing") {
            CHECK(workspace.answer_trust_prompt(editor.context(), false));
            CHECK_FALSE(editor.context().trust_prompt().has_value());
            CHECK_FALSE(editor.application().trust().is_trusted(other));
            CHECK_FALSE(editor.application().has_pending_project_open());
            draw_frame(editor, workspace, scope);
            scope.begin_frame();
            CHECK_FALSE(ImGui::IsPopupOpen("trust_project"));
            scope.end_frame();
            CHECK(editor.context().project()->description().name == "editor_test");
        }
        SUBCASE("Trust and open trusts the project and opens it") {
            CHECK(workspace.answer_trust_prompt(editor.context(), true));
            CHECK(workspace.trust_prompt_error().empty());
            CHECK(editor.application().trust().is_trusted(other));
            CHECK_FALSE(editor.context().trust_prompt().has_value());
            CHECK(editor.application().has_pending_project_open());
            editor.pump(1);
            CHECK(editor.context().project()->description().name == "downloaded");
        }
        SUBCASE("a project that vanished meanwhile leaves the question open with the reason") {
            std::error_code ignored = {};
            REQUIRE(std::filesystem::remove_all(other, ignored) > 0);
            CHECK_FALSE(workspace.answer_trust_prompt(editor.context(), true));
            CHECK(workspace.trust_prompt_error().find("PATH_NOT_FOUND") != std::string::npos);
            CHECK(editor.context().trust_prompt().has_value());
            CHECK_FALSE(editor.application().trust().is_trusted(other));
            draw_frame(editor, workspace, scope);
            // Don't open still closes it, and the error goes with it.
            CHECK(workspace.answer_trust_prompt(editor.context(), false));
            CHECK(workspace.trust_prompt_error().empty());
        }
        SUBCASE("Trust and open while playing keeps the answer and leaves the opening to a later request") {
            (void) editor.ok("play.start");
            CHECK_FALSE(workspace.answer_trust_prompt(editor.context(), true));
            CHECK(editor.application().trust().is_trusted(other));
            CHECK_FALSE(editor.context().trust_prompt().has_value());
            CHECK_FALSE(editor.application().has_pending_project_open());
            (void) editor.ok("play.stop");
            (void) editor.ok("project.open", core::json::object({{"path", other.generic_string()}}));
        }
        SUBCASE("an answer from a protocol client closes the window's question on the next frame") {
            (void) editor.ok("project.trust", core::json::object({{"path", other.generic_string()}}));
            draw_frame(editor, workspace, scope);
            scope.begin_frame();
            CHECK_FALSE(ImGui::IsPopupOpen("trust_project"));
            scope.end_frame();
        }
    }

    TEST_CASE("editor_workspace - Ctrl+Z and F5 work whatever the panels show") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Undone");
        editor_workspace workspace = {};
        workspace.create_default_panels(editor.context());
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        // Shortcut routes are claimed one frame and honoured the next.
        draw_frame(editor, workspace, scope);
        ImGuiIO &io = ImGui::GetIO();
        io.AddKeyEvent(shortcut_modifier(), true);
        io.AddKeyEvent(ImGuiKey_Z, true);
        draw_frame(editor, workspace, scope);
        CHECK(editor.scene().find_guid(*core::uuid::parse(guid)).is_null());
        CHECK(editor.context().undo().can_redo());
        io.AddKeyEvent(ImGuiKey_Z, false);
        io.AddKeyEvent(shortcut_modifier(), false);
        draw_frame(editor, workspace, scope);
        CHECK(editor.context().play().state() == play_state::EDITING);
        io.AddKeyEvent(ImGuiKey_F5, true);
        draw_frame(editor, workspace, scope);
        io.AddKeyEvent(ImGuiKey_F5, false);
        draw_frame(editor, workspace, scope);
        CHECK(editor.context().play().state() == play_state::PLAYING);
        // F5 is Play: nothing to do while playing, and it resumes a paused game as the toolbar's Play button does.
        // Playing, it sends no command at all: one the dispatcher refused (play.start, play.resume) would leave the
        // state as it is, but log its refusal.
        {
            const testing::log_capture logs;
            io.AddKeyEvent(ImGuiKey_F5, true);
            draw_frame(editor, workspace, scope);
            io.AddKeyEvent(ImGuiKey_F5, false);
            draw_frame(editor, workspace, scope);
            CHECK(editor.context().play().state() == play_state::PLAYING);
            CHECK(logs.count(core::log_level::WARN) == 0);
        }
        (void) editor.ok("play.pause");
        io.AddKeyEvent(ImGuiKey_F5, true);
        draw_frame(editor, workspace, scope);
        io.AddKeyEvent(ImGuiKey_F5, false);
        draw_frame(editor, workspace, scope);
        CHECK(editor.context().play().state() == play_state::PLAYING);
        io.AddKeyEvent(ImGuiMod_Shift, true);
        io.AddKeyEvent(ImGuiKey_F5, true);
        draw_frame(editor, workspace, scope);
        io.AddKeyEvent(ImGuiKey_F5, false);
        io.AddKeyEvent(ImGuiMod_Shift, false);
        draw_frame(editor, workspace, scope);
        CHECK(editor.context().play().state() == play_state::EDITING);
    }

    TEST_CASE("editor_workspace - Play > Play starts the scene and resumes a paused game, as F5 and the toolbar do") {
        editor_test::headless_editor editor = {};
        editor_workspace workspace = {};
        workspace.create_default_panels(editor.context());
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        draw_frame(editor, workspace, scope);
        click_menu(editor, workspace, scope, "Play", "Play");
        CHECK(editor.context().play().state() == play_state::PLAYING);
        // Playing, Play has nothing to do: the item is disabled, and even an activation by id changes nothing.
        click_menu(editor, workspace, scope, "Play", "Play");
        CHECK(editor.context().play().state() == play_state::PLAYING);
        (void) editor.ok("play.pause");
        click_menu(editor, workspace, scope, "Play", "Play");
        CHECK(editor.context().play().state() == play_state::PLAYING);
        (void) editor.ok("play.stop");
    }

    TEST_CASE("editor_workspace - Ctrl+S on a scene without a path opens Save scene as") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("scene.new", core::json::object({{"name", ""}}));
        editor_workspace workspace = {};
        workspace.create_default_panels(editor.context());
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        draw_frame(editor, workspace, scope);
        ImGuiIO &io = ImGui::GetIO();
        io.AddKeyEvent(shortcut_modifier(), true);
        io.AddKeyEvent(ImGuiKey_S, true);
        draw_frame(editor, workspace, scope);
        io.AddKeyEvent(ImGuiKey_S, false);
        io.AddKeyEvent(shortcut_modifier(), false);
        draw_frame(editor, workspace, scope);
        CHECK(workspace.save_as_pending());
        CHECK(workspace.save_as_path() == "scenes/untitled");
    }

    TEST_CASE("editor_workspace - the menus open their dialogs, and Escape closes them") {
        const std::array<std::array<const char *, 3>, 7> dialogs = {{
            {"File", "Open project...", "open_project"},
            {"File", "New project...", "new_project"},
            {"File", "Open scene...", "open_scene"},
            {"Assets", "Import...", "import_asset"},
            {"Assets", "New folder...", "new_folder"},
            {"Assets", "New material...", "new_material"},
            {"Help", "About Conjure...", "about"},
        }};
        editor_test::headless_editor editor = {};
        (void) editor.ok("scene.save");
        for (const std::array<const char *, 3> &dialog : dialogs) {
            CAPTURE(dialog[1]);
            // A fresh context per dialog: each starts from a menu bar nobody navigated yet.
            editor_workspace workspace = {};
            set_up(editor, workspace);
            imgui_frame_scope scope{};
            editor_test::ui_kit uiKit;
            draw_frame(editor, workspace, scope);
            draw_frame(editor, workspace, scope);
            click_menu(editor, workspace, scope, dialog[0], dialog[1]);
            CHECK(popup_open(editor, workspace, scope, dialog[2]));
            CHECK(popup_open(editor, workspace, scope, dialog[2]));
            press_escape(editor, workspace, scope);
            CHECK_FALSE(popup_open(editor, workspace, scope, dialog[2]));
        }
    }

    TEST_CASE("editor_workspace - the default layout docks the panels of its regions, and Export and Themes float") {
        editor_test::headless_editor editor = {};
        editor_workspace workspace = {};
        set_up(editor, workspace);
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        draw_frame(editor, workspace, scope);
        REQUIRE(workspace.default_layouts_built() == 1);
        // Closed by default, all four: History has a region; the Export dialog, the Theme editor and the Widget gallery
        // have none.
        for (const char *name : {"history", "export", theme_editor_panel::REGISTRY_NAME, "widget_gallery"}) {
            REQUIRE(workspace.open_panel(name));
        }
        draw_frame(editor, workspace, scope);
        draw_frame(editor, workspace, scope);
        const ImGuiWindow *history = panel_window("history");
        REQUIRE(history != nullptr);
        CHECK(history->DockId != 0);
        for (const char *name : {"export", theme_editor_panel::REGISTRY_NAME, "widget_gallery"}) {
            CAPTURE(name);
            const ImGuiWindow *floating = panel_window(name);
            REQUIRE(floating != nullptr);
            CHECK(floating->DockId == 0);
        }
    }

    TEST_CASE("editor_workspace - Window > Reset layout rebuilds the layout and Window shows and hides panels") {
        editor_test::headless_editor editor = {};
        {
            editor_workspace workspace = {};
            set_up(editor, workspace);
            imgui_frame_scope scope{};
            editor_test::ui_kit uiKit;
            draw_frame(editor, workspace, scope);
            REQUIRE(workspace.default_layouts_built() == 1);
            click_menu(editor, workspace, scope, "Window", "Reset layout");
            CHECK(workspace.default_layouts_built() == 2);
        }
        {
            editor_workspace workspace = {};
            set_up(editor, workspace);
            imgui_frame_scope scope{};
            editor_test::ui_kit uiKit;
            draw_frame(editor, workspace, scope);
            CHECK(workspace.find_panel("history") == nullptr);
            // Window's items are keyed by the registry name and labelled with the title.
            click_menu(editor, workspace, scope, "Window", "history");
            REQUIRE(workspace.find_panel("history") != nullptr);
            CHECK(workspace.find_panel("history")->is_open());
        }
        {
            editor_workspace workspace = {};
            set_up(editor, workspace);
            imgui_frame_scope scope{};
            editor_test::ui_kit uiKit;
            draw_frame(editor, workspace, scope);
            REQUIRE(workspace.find_panel("console") != nullptr);
            click_menu(editor, workspace, scope, "Window", "console");
            CHECK_FALSE(workspace.find_panel("console")->is_open());
        }
        {
            // Entity > Create empty sends entity.create.
            editor_workspace workspace = {};
            set_up(editor, workspace);
            imgui_frame_scope scope{};
            editor_test::ui_kit uiKit;
            draw_frame(editor, workspace, scope);
            const u32 before = editor.context().world().entity_count();
            click_menu(editor, workspace, scope, "Entity", "Create empty");
            CHECK(editor.context().world().entity_count() == before + 1);
        }
    }

    TEST_CASE("editor_workspace - the Entity and Edit menus act on the selection") {
        editor_test::headless_editor editor = {};
        const std::string parent = editor.create_entity("Parent");
        const std::string leaf = editor.create_entity("Leaf");
        const std::string other = editor.create_entity("Other");
        // Each click in a fresh workspace and context: each starts from a menu bar nobody navigated yet.
        const auto click = [&editor](const char *menu, const char *item) {
            editor_workspace workspace = {};
            set_up(editor, workspace);
            imgui_frame_scope scope{};
            editor_test::ui_kit uiKit;
            draw_frame(editor, workspace, scope);
            click_menu(editor, workspace, scope, menu, item);
        };
        const auto select = [&editor](core::json::document guids) {
            (void) editor.ok("selection.set", core::json::object({{"entities", std::move(guids)}}));
        };
        const auto exists = [&editor](std::string_view guid) {
            return editor.send("entity.get", core::json::object({{"entity", guid}})).ok;
        };

        // Create child: a child of the primary selection.
        select(core::json::array({parent}));
        u32 count = editor.context().world().entity_count();
        click("Entity", "Create child");
        CHECK(editor.context().world().entity_count() == count + 1);
        const core::json::document made = editor.ok("entity.get", core::json::object({{"entity", "Parent/Entity"}}));
        CHECK(made.root()["parent"].as_string() == parent);
        const std::string child(made.root()["guid"].as_string());

        // Duplicate: a copy of the primary selection.
        select(core::json::array({leaf}));
        count = editor.context().world().entity_count();
        click("Entity", "Duplicate");
        CHECK(editor.context().world().entity_count() == count + 1);

        // Delete: the whole selection.
        select(core::json::array({leaf, other}));
        count = editor.context().world().entity_count();
        click("Entity", "Delete");
        CHECK(editor.context().world().entity_count() == count - 2);
        CHECK_FALSE(exists(leaf));
        CHECK_FALSE(exists(other));

        // Edit > Delete selection does the same, undoably.
        select(core::json::array({child}));
        count = editor.context().world().entity_count();
        click("Edit", "Delete selection");
        CHECK(editor.context().world().entity_count() == count - 1);
        CHECK_FALSE(exists(child));
        CHECK(exists(parent));
        (void) editor.ok("history.undo");
        CHECK(exists(child));
    }

    TEST_CASE("editor_workspace - File > Recent projects opens the project chosen in its list") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("scene.save");
        testing::temp_directory other = {};
        CONJURE_REQUIRE_OK(other.write_text(
          "project.json",
          R"({"schema_version": 1, "name": "other", "assets_root": "assets"})"
        ));
        editor.context().user_settings().recentProjects.push_back(recent_project{other.path(), "Other"});
        editor.trust_project(other.path());
        editor_workspace workspace = {};
        set_up(editor, workspace);
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        draw_frame(editor, workspace, scope);
        const ImGuiWindow *bar = ImGui::FindWindowByName("##MainMenuBar");
        REQUIRE(bar != nullptr);
        ImGui::ActivateItemByID(ImHashStr("File", 0, ImHashStr("##MenuBar", 0, bar->ID)));
        draw_frame(editor, workspace, scope);
        draw_frame(editor, workspace, scope);
        ImGuiWindow *file = ImGui::FindWindowByName("###Menu_00");
        REQUIRE(file != nullptr);
        REQUIRE(file->Active);
        ImGui::ActivateItemByID(file->GetID("Recent projects"));
        draw_frame(editor, workspace, scope);
        draw_frame(editor, workspace, scope);
        ImGuiWindow *recent = ImGui::FindWindowByName("###Menu_01");
        REQUIRE(recent != nullptr);
        REQUIRE(recent->Active);
        // Each entry is drawn under its index, keyed "project", the folder in the shortcut column: two projects may
        // share a name.
        const u64 index = 0;
        const ImGuiID entry = ImHashStr("project", 0, ImHashData(&index, sizeof(index), recent->ID));
        const kit::record_item *item = kit::current()->record().find_id(entry);
        REQUIRE(item != nullptr);
        // The folder in the shortcut column with the end that tells projects apart kept (display::elide_path).
        const std::string_view shown = kit::current()->record().text_of(*item);
        CHECK(shown.starts_with("Other "));
        CHECK(shown.ends_with(other.path().filename().generic_string()));
        ImGui::ActivateItemByID(entry);
        draw_frame(editor, workspace, scope);
        draw_frame(editor, workspace, scope);
        REQUIRE(editor.context().host() != nullptr);
        CHECK(editor.context().host()->has_pending_project_open());
        editor.pump();
        REQUIRE(editor.context().project() != nullptr);
        CHECK(editor.context().project()->description().name == "other");
    }

    TEST_CASE("editor_workspace - Help > About Conjure names the version, the build, the GPU and the AI port") {
        editor_test::headless_editor editor = {};
        editor_workspace workspace = {};
        set_up(editor, workspace);
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        draw_frame(editor, workspace, scope);
        click_menu(editor, workspace, scope, "Help", "About Conjure...");
        REQUIRE(popup_open(editor, workspace, scope, "about"));
        // The lines the dialog shows, as kit labels in its window.
        const ImGuiWindow *about = dialog_window("about");
        const std::string version = std::format("Conjure {}", engine::engine_version_string());
        const kit::record_item *title = find_text(kit::widget_kind::LABEL, version);
        REQUIRE(title != nullptr);
        CHECK(title->text == kit::colour_token::STRONG);
        CHECK(about->Rect().Contains(ImVec2(title->bounds.min.x, title->bounds.min.y)));
        CHECK(find_text(
          kit::widget_kind::LABEL,
          std::format("Build configuration: {}", CONJURE_CONFIGURATION_NAME)
        ) != nullptr);
        bool gpu = false;
        for (const kit::record_item &item : kit::current()->record().items()) {
            gpu = gpu || kit::current()->record().text_of(item).starts_with("GPU: ");
        }
        CHECK(gpu);
        // The test editor runs no protocol server.
        CHECK(find_text(kit::widget_kind::LABEL, "AI protocol: off") != nullptr);
        // Close (the default button, so Enter too) closes it.
        click_dialog_button(editor, workspace, scope, "about", "confirm");
        CHECK_FALSE(popup_open(editor, workspace, scope, "about"));
    }

    TEST_CASE("editor_workspace - New folder and New material create what was typed and keep a refusal in the dialog") {
        constexpr const char *FOLDER_DIALOG = "new_folder";
        constexpr const char *MATERIAL_DIALOG = "new_material";
        editor_test::headless_editor editor = {};
        const std::filesystem::path assets = editor.project_directory() / "assets";
        {
            editor_workspace workspace = {};
            set_up(editor, workspace);
            imgui_frame_scope scope{};
            editor_test::ui_kit uiKit;
            draw_frame(editor, workspace, scope);
            click_menu(editor, workspace, scope, "Assets", "New folder...");
            REQUIRE(popup_open(editor, workspace, scope, FOLDER_DIALOG));
            // Nothing typed: a sentence, nothing sent, the dialog stays.
            type_into_dialog(editor, workspace, scope, FOLDER_DIALOG, "path", "   ", true);
            CHECK(popup_open(editor, workspace, scope, FOLDER_DIALOG));
            CHECK(workspace.dialog_problem() == "Enter a path under assets://.");
            // The sentence shows under the field, in the error colour.
            const kit::record_item *problem = find_text(kit::widget_kind::LABEL, workspace.dialog_problem());
            REQUIRE(problem != nullptr);
            CHECK(problem->text == kit::colour_token::ERR);
            type_into_dialog(editor, workspace, scope, FOLDER_DIALOG, "path", "textures/ui", true);
            CHECK(std::filesystem::is_directory(assets / "textures" / "ui"));
            CHECK_FALSE(popup_open(editor, workspace, scope, FOLDER_DIALOG));
        }
        {
            // The command refuses a folder that is there already: its reason stays in the open dialog.
            editor_workspace workspace = {};
            set_up(editor, workspace);
            imgui_frame_scope scope{};
            editor_test::ui_kit uiKit;
            draw_frame(editor, workspace, scope);
            click_menu(editor, workspace, scope, "Assets", "New folder...");
            type_into_dialog(editor, workspace, scope, FOLDER_DIALOG, "path", "textures/ui", true);
            CHECK(popup_open(editor, workspace, scope, FOLDER_DIALOG));
            CHECK(workspace.dialog_problem().find("already exists") != std::string::npos);
        }
        {
            editor_workspace workspace = {};
            set_up(editor, workspace);
            imgui_frame_scope scope{};
            editor_test::ui_kit uiKit;
            draw_frame(editor, workspace, scope);
            click_menu(editor, workspace, scope, "Assets", "New material...");
            type_into_dialog(editor, workspace, scope, MATERIAL_DIALOG, "path", "materials/stone.cmat", true);
            CHECK(std::filesystem::is_regular_file(assets / "materials" / "stone.cmat"));
            CHECK(workspace.dialog_problem().empty());
            CHECK_FALSE(popup_open(editor, workspace, scope, MATERIAL_DIALOG));
        }
    }

    TEST_CASE("editor_workspace - Import copies the typed file into the folder typed under Into") {
        constexpr const char *IMPORT_DIALOG = "import_asset";
        editor_test::headless_editor editor = {};
        const std::filesystem::path source = editor_test::write_tiny_png(
          editor.project_directory() / "incoming" / "cell.png"
        );
        {
            // Import with nothing typed asks for the file.
            editor_workspace workspace = {};
            set_up(editor, workspace);
            imgui_frame_scope scope{};
            editor_test::ui_kit uiKit;
            draw_frame(editor, workspace, scope);
            click_menu(editor, workspace, scope, "Assets", "Import...");
            click_dialog_button(editor, workspace, scope, IMPORT_DIALOG, "confirm");
            CHECK(popup_open(editor, workspace, scope, IMPORT_DIALOG));
            CHECK(workspace.dialog_problem() == "Enter the file to import.");
        }
        {
            editor_workspace workspace = {};
            set_up(editor, workspace);
            imgui_frame_scope scope{};
            editor_test::ui_kit uiKit;
            draw_frame(editor, workspace, scope);
            click_menu(editor, workspace, scope, "Assets", "Import...");
            const std::string typed = "\"" + source.generic_string() + "\"";
            // Both typed, the second still being edited when Import is clicked: its text is written first.
            type_into_dialog(editor, workspace, scope, IMPORT_DIALOG, "file", typed.c_str(), false);
            type_into_dialog(editor, workspace, scope, IMPORT_DIALOG, "into", "imported/", false);
            click_dialog_button(editor, workspace, scope, IMPORT_DIALOG, "confirm");
            CHECK(workspace.dialog_problem().empty());
            CHECK_FALSE(popup_open(editor, workspace, scope, IMPORT_DIALOG));
            // Into names a folder: the file keeps its name inside it.
            CHECK(std::filesystem::is_regular_file(editor.project_directory() / "assets" / "imported" / "cell.png"));
            CHECK(std::filesystem::is_regular_file(
              editor.project_directory() / "assets" / "imported" / "cell.png.meta"
            ));
        }
    }

    TEST_CASE("editor_workspace - New project's dialog creates the project named under Name inside Folder") {
        constexpr const char *PROJECT_DIALOG = "new_project";
        editor_test::headless_editor editor = {};
        testing::temp_directory parent = {};
        editor_workspace workspace = {};
        set_up(editor, workspace);
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        draw_frame(editor, workspace, scope);
        click_menu(editor, workspace, scope, "File", "New project...");
        type_into_dialog(editor, workspace, scope, PROJECT_DIALOG, "name", "From Dialog", false);
        const std::string folder = parent.path().generic_string();
        type_into_dialog(editor, workspace, scope, PROJECT_DIALOG, "folder", folder.c_str(), true);
        CHECK(workspace.dialog_problem().empty());
        CHECK(std::filesystem::is_regular_file(parent.path() / "From Dialog" / "project.json"));
        editor.pump();
        REQUIRE(editor.context().project() != nullptr);
        CHECK(editor.context().project()->description().name == "From Dialog");
    }

    TEST_CASE("editor_workspace - Open scene's dialog opens the scene chosen in its list") {
        constexpr const char *SCENE_DIALOG = "open_scene";
        editor_test::headless_editor editor = {};
        (void) editor.ok("scene.save");
        (void) editor.ok("scene.new", core::json::object({{"name", "other"}, {"path", "scenes/other.scene.json"}}));
        (void) editor.ok("scene.save");
        const core::json::document listed = editor.ok("project.list_scenes");
        const core::json::value scenes = listed.root()["scenes"];
        REQUIRE(scenes.size() == 2);
        // The second row of the list, whichever scene it is, so the choice (not the default row) is what opens.
        const std::string chosen = std::string(scenes[1].as_string());
        editor_workspace workspace = {};
        set_up(editor, workspace);
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        draw_frame(editor, workspace, scope);
        click_menu(editor, workspace, scope, "File", "Open scene...");
        REQUIRE(popup_open(editor, workspace, scope, SCENE_DIALOG));
        // The scene field shows the first scene; pressed, it lists the project's scenes under it.
        const std::string first = std::string(scenes[0].as_string()).substr(std::string_view("assets://").size());
        const std::string label = chosen.substr(std::string_view("assets://").size());
        const kit::record_item *field = kit::current()->record().find_id(dialog_item(SCENE_DIALOG, "scene"));
        REQUIRE(field != nullptr);
        CHECK(field->kind == kit::widget_kind::DROPDOWN);
        CHECK(kit::current()->record().text_of(*field) == first);
        ImGui::ActivateItemByID(field->id);
        draw_frame(editor, workspace, scope);
        draw_frame(editor, workspace, scope);
        std::vector<const kit::record_item *> rows = list_rows();
        REQUIRE(rows.size() == 2);
        CHECK(kit::current()->record().text_of(*rows[1]) == label);
        // The second row is the choice: the list closes and the field shows it; Open opens it.
        ImGui::ActivateItemByID(rows[1]->id);
        draw_frame(editor, workspace, scope);
        draw_frame(editor, workspace, scope);
        CHECK(list_rows().empty());
        REQUIRE(popup_open(editor, workspace, scope, SCENE_DIALOG));
        field = kit::current()->record().find_id(dialog_item(SCENE_DIALOG, "scene"));
        REQUIRE(field != nullptr);
        CHECK(kit::current()->record().text_of(*field) == label);
        click_dialog_button(editor, workspace, scope, SCENE_DIALOG, "confirm");
        CHECK(workspace.dialog_problem().empty());
        CHECK(editor.context().scene_path() == chosen);
        CHECK_FALSE(popup_open(editor, workspace, scope, SCENE_DIALOG));
    }

    TEST_CASE("editor_workspace - Open scene without a scene says how to make one, and Open is disabled") {
        editor_test::headless_editor_options options = {};
        options.withScene = false;
        editor_test::headless_editor editor(options);
        REQUIRE(editor.ok("project.list_scenes").root()["scenes"].size() == 0);
        editor_workspace workspace = {};
        set_up(editor, workspace);
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        draw_frame(editor, workspace, scope);
        click_menu(editor, workspace, scope, "File", "Open scene...");
        REQUIRE(popup_open(editor, workspace, scope, "open_scene"));
        constexpr std::string_view NO_SCENE = "This project has no scene yet: File > New scene makes one.";
        CHECK(find_text(kit::widget_kind::LABEL, NO_SCENE) != nullptr);
        const kit::record_item *open = kit::current()->record().find_id(dialog_item("open_scene", "confirm"));
        REQUIRE(open != nullptr);
        CHECK(open->has(kit::item_state_flags::DISABLED));
        // Enter does nothing with no scene to open; Escape closes the dialog.
        const testing::log_capture logs;
        ImGui::GetIO().AddKeyEvent(ImGuiKey_Enter, true);
        draw_frame(editor, workspace, scope);
        ImGui::GetIO().AddKeyEvent(ImGuiKey_Enter, false);
        CHECK(popup_open(editor, workspace, scope, "open_scene"));
        CHECK(logs.count(core::log_level::WARN) == 0);
        press_escape(editor, workspace, scope);
        CHECK_FALSE(popup_open(editor, workspace, scope, "open_scene"));
    }

    TEST_CASE("editor_workspace - Play > Step advances the paused game by one fixed update, as the toolbar's Step") {
        editor_test::headless_editor editor = {};
        editor_workspace workspace = {};
        set_up(editor, workspace);
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        draw_frame(editor, workspace, scope);
        (void) editor.ok("play.start");
        (void) editor.ok("play.pause");
        u64 before = editor.context().engine().time().fixedStepIndex;
        click_menu(editor, workspace, scope, "Play", "Step");
        editor.pump(2);
        CHECK(editor.context().engine().time().fixedStepIndex == before + 1);
        before = editor.context().engine().time().fixedStepIndex;
        click_menu(editor, workspace, scope, "Play", "Step");
        editor.pump(2);
        click_menu(editor, workspace, scope, "Play", "Step");
        editor.pump(2);
        CHECK(editor.context().engine().time().fixedStepIndex == before + 2);
        // An agent still steps by more in one request: play.step keeps its count.
        before = editor.context().engine().time().fixedStepIndex;
        (void) editor.ok("play.step", core::json::object({{"fixedSteps", 5}}));
        editor.pump(2);
        CHECK(editor.context().engine().time().fixedStepIndex == before + 5);
        (void) editor.ok("play.stop");
    }

    TEST_CASE("editor_workspace - Edit > Undo and Redo and Ctrl+Z and Ctrl+Y undo and redo without toolbar buttons") {
        // The owner's ruling of 2026-11-18: the toolbar has no Undo or Redo; the Edit menu and the shortcuts do it.
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Undone");
        const auto exists = [&editor, &guid]() {
            return !editor.scene().find_guid(*core::uuid::parse(guid)).is_null();
        };
        editor_workspace workspace = {};
        set_up(editor, workspace);
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        draw_frame(editor, workspace, scope);
        draw_frame(editor, workspace, scope);
        CHECK(uiKit.kit().record().find("history.undo") == nullptr);
        CHECK(uiKit.kit().record().find("history.redo") == nullptr);

        click_menu(editor, workspace, scope, "Edit", "Undo");
        CHECK_FALSE(exists());
        click_menu(editor, workspace, scope, "Edit", "Redo");
        CHECK(exists());

        ImGuiIO &io = ImGui::GetIO();
        const auto press = [&](ImGuiKey key) {
            io.AddKeyEvent(shortcut_modifier(), true);
            io.AddKeyEvent(key, true);
            draw_frame(editor, workspace, scope);
            io.AddKeyEvent(key, false);
            io.AddKeyEvent(shortcut_modifier(), false);
            draw_frame(editor, workspace, scope);
        };
        press(ImGuiKey_Z);
        CHECK_FALSE(exists());
        CHECK(editor.context().undo().can_redo());
        press(ImGuiKey_Y);
        CHECK(exists());

        // While play freezes the stack the shortcuts and the menu items send nothing (no refusal is logged) and change
        // nothing. The items are disabled then, and an activation by id (keyboard navigation's) still presses one.
        (void) editor.ok("play.start");
        {
            const testing::log_capture logs;
            press(ImGuiKey_Z);
            press(ImGuiKey_Y);
            click_menu(editor, workspace, scope, "Edit", "Undo");
            click_menu(editor, workspace, scope, "Edit", "Redo");
            editor.pump(2);
            CHECK(logs.count(core::log_level::WARN) == 0);
            CHECK(exists());
        }
        CHECK(editor.context().undo().can_undo());
        CHECK_FALSE(editor.context().undo().can_redo());
        (void) editor.ok("play.stop");
        CHECK(exists());
        press(ImGuiKey_Z);
        CHECK_FALSE(exists());
    }

    TEST_CASE("regression - a disabled menu item never acts, even when activated by id") {
        // ImGui presses a disabled item on an activation by id (ActivateItemByID, a navigation cursor left on it when
        // it became disabled); the command it sent was refused with a WARN. Editing, with nothing selected:
        editor_test::headless_editor editor = {};
        (void) editor.create_entity("Kept");
        (void) editor.ok("selection.clear");
        editor_workspace workspace = {};
        set_up(editor, workspace);
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        draw_frame(editor, workspace, scope);
        draw_frame(editor, workspace, scope);
        const u64 revision = editor.context().revision();
        {
            const testing::log_capture logs;
            for (const char *item : {"Pause", "Resume", "Step", "Stop"}) {
                const std::string_view label = item;
                CAPTURE(label);
                click_menu(editor, workspace, scope, "Play", item);
                editor.pump(2);
                CHECK(editor.context().play().state() == play_state::EDITING);
            }
            for (const char *item : {"Create child", "Duplicate", "Delete"}) {
                const std::string_view label = item;
                CAPTURE(label);
                click_menu(editor, workspace, scope, "Entity", item);
                editor.pump(2);
            }
            click_menu(editor, workspace, scope, "Edit", "Delete selection");
            editor.pump(2);
            CHECK(logs.count(core::log_level::WARN) == 0);
            CHECK(logs.count(core::log_level::ERR) == 0);
        }
        CHECK(editor.context().revision() == revision);

        // Playing: the File menu's project and scene dialogs wait for Stop.
        (void) editor.ok("play.start");
        const std::array<std::array<const char *, 2>, 3> dialogs = {{
            {"New project...", "new_project"},
            {"Open project...", "open_project"},
            {"Open scene...", "open_scene"},
        }};
        {
            const testing::log_capture logs;
            for (const std::array<const char *, 2> &dialog : dialogs) {
                const std::string_view item = dialog[0];
                CAPTURE(item);
                click_menu(editor, workspace, scope, "File", dialog[0]);
                CHECK_FALSE(popup_open(editor, workspace, scope, dialog[1]));
            }
            CHECK(logs.count(core::log_level::WARN) == 0);
        }
        CHECK(editor.context().play().state() == play_state::PLAYING);
        (void) editor.ok("play.stop");
    }

    TEST_CASE("editor_workspace - a menu item's shortcut is the kit's hint, a disabled item the kit's disabled text") {
        // The kit draws the menus (04b 3.16.12): an enabled item's shortcut is a hint in faint at rest, and a
        // disabled item's label and shortcut are in the kit's disabled text at full opacity, never ImGui's fade.
        editor_test::headless_editor editor = {};
        (void) editor.create_entity("Undone");
        (void) editor.ok("selection.clear");
        editor.context().user_settings().activeTheme = "High contrast";
        editor.context().sync_themes();
        editor_workspace workspace = {};
        set_up(editor, workspace);
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        testing::temp_directory fonts = {};
        uiKit.load_fonts(fonts.path());
        draw_frame(editor, workspace, scope);
        draw_frame(editor, workspace, scope);
        const kit::token_set &tokens = uiKit.kit().tokens();
        const theme_colour hint = tokens.colour(kit::colour_token::FAINT);
        const theme_colour disabled = tokens.colour(kit::colour_token::DISABLED_TEXT);
        REQUIRE(to_string(hint) == "#c4c4c4");
        REQUIRE(to_string(disabled) == "#898989");
        REQUIRE(editor.context().undo().can_undo());
        REQUIRE_FALSE(editor.context().undo().can_redo());
        REQUIRE(editor.context().selection().empty());

        // Undo is enabled: its shortcut is a hint, in faint as the kit's hints are. Redo and Delete selection are
        // disabled: their labels and shortcuts are in the kit's disabled text, at full opacity.
        const ImGuiWindow *edit = open_menu(editor, workspace, scope, "Edit");
        CHECK(editor_test::count_text_vertices(edit, hint) == glyph_vertices("Ctrl+Z"));
        const usize redo = glyph_vertices("Redo") + glyph_vertices("Ctrl+Y");
        const usize deleteSelection = glyph_vertices("Delete selection") + glyph_vertices("Del");
        CHECK(editor_test::count_text_vertices(edit, disabled) == redo + deleteSelection);
        press_escape(editor, workspace, scope);
        // The Help menu's AI protocol line is a disabled item too.
        const ImGuiWindow *help = open_menu(editor, workspace, scope, "Help");
        // The popup, reused for another menu, stays hidden for a frame while it fits its new items.
        draw_frame(editor, workspace, scope);
        CHECK(editor_test::count_text_vertices(help, disabled) == glyph_vertices("AI protocol off"));
        press_escape(editor, workspace, scope);

        // A disabled submenu looks the same: File > Recent projects while playing, as a project switch waits for Stop,
        // beside New project... and the other disabled items. Its label and its arrow are in the kit's disabled text,
        // and nothing is in ImGui's faded text.
        const theme_colour faded = faded_text(tokens);
        REQUIRE(faded.a < 255);
        editor.context().user_settings().recentProjects.push_back(
          recent_project{editor.project_directory() / "other", "Other"}
        );
        (void) editor.ok("play.start");
        const ImGuiWindow *file = open_menu(editor, workspace, scope, "File");
        draw_frame(editor, workspace, scope);
        const usize projects = glyph_vertices("New project...") + glyph_vertices("Open project...") +
          glyph_vertices("Recent projects");
        const usize scenes = glyph_vertices("New scene") + glyph_vertices("Open scene...") +
          glyph_vertices("Save scene") + glyph_vertices("Ctrl+S") + glyph_vertices("Save scene as...");
        CHECK(editor_test::count_text_vertices(file, disabled) == projects + scenes);
        // The arrow is a shape, so it holds the disabled vertices that are not glyphs.
        CHECK(editor_test::count_vertices(file, disabled) > projects + scenes);
        CHECK(editor_test::count_vertices(file, faded) == 0);
        press_escape(editor, workspace, scope);
        (void) editor.ok("play.stop");

        // Every colour and style the menus pushed were popped.
        CHECK(ImGui::GetCurrentContext()->ColorStack.Size == 0);
        CHECK(ImGui::GetCurrentContext()->StyleVarStack.Size == 0);
    }

    TEST_CASE("editor_workspace - a menu whose items are all disabled shows its title disabled, one rule for all") {
        // 3.16.12: on the start screen Play was enabled with every item in it disabled, while Assets, Entity and
        // Window were disabled.
        const auto titles_disabled = [](std::initializer_list<const char *> titles) {
            for (const char *title : titles) {
                CAPTURE(title);
                const kit::record_item *item = kit::current()->record().find(title);
                REQUIRE(item != nullptr);
                CHECK(item->has(kit::item_state_flags::DISABLED));
            }
        };
        const auto titles_enabled = [](std::initializer_list<const char *> titles) {
            for (const char *title : titles) {
                CAPTURE(title);
                const kit::record_item *item = kit::current()->record().find(title);
                REQUIRE(item != nullptr);
                CHECK_FALSE(item->has(kit::item_state_flags::DISABLED));
            }
        };
        {
            // No project: only File (projects, Quit), Edit (the preferences) and Help (About) have an item to use.
            editor_test::headless_editor_options options = {};
            options.withProject = false;
            editor_test::headless_editor editor(options);
            editor_workspace workspace = {};
            workspace.create_default_panels(editor.context());
            imgui_frame_scope scope{};
            editor_test::ui_kit uiKit;
            draw_frame(editor, workspace, scope);
            draw_frame(editor, workspace, scope);
            titles_disabled({"Assets", "Entity", "Play", "Window"});
            titles_enabled({"File", "Edit", "Help"});
        }
        {
            // A project without a scene: nothing to play and no entity to make, so Play and Entity are disabled.
            editor_test::headless_editor_options options = {};
            options.withScene = false;
            editor_test::headless_editor editor(options);
            REQUIRE_FALSE(editor.context().has_scene());
            editor_workspace workspace = {};
            set_up(editor, workspace);
            imgui_frame_scope scope{};
            editor_test::ui_kit uiKit;
            draw_frame(editor, workspace, scope);
            draw_frame(editor, workspace, scope);
            titles_disabled({"Entity", "Play"});
            titles_enabled({"File", "Edit", "Assets", "Window", "Help"});
            // An activation by id opens neither.
            const ImGuiWindow *bar = ImGui::FindWindowByName("##MainMenuBar");
            REQUIRE(bar != nullptr);
            ImGui::ActivateItemByID(ImHashStr("Play", 0, ImHashStr("##MenuBar", 0, bar->ID)));
            draw_frame(editor, workspace, scope);
            draw_frame(editor, workspace, scope);
            CHECK(ImGui::GetCurrentContext()->OpenPopupStack.Size == 0);
        }
        {
            // A scene, editing and then playing: Play has an item to use in both, and every title is enabled.
            editor_test::headless_editor editor = {};
            editor_workspace workspace = {};
            set_up(editor, workspace);
            imgui_frame_scope scope{};
            editor_test::ui_kit uiKit;
            draw_frame(editor, workspace, scope);
            draw_frame(editor, workspace, scope);
            titles_enabled({"File", "Edit", "Assets", "Entity", "Play", "Window", "Help"});
            (void) editor.ok("play.start");
            draw_frame(editor, workspace, scope);
            draw_frame(editor, workspace, scope);
            titles_enabled({"Play", "Entity"});
            (void) editor.ok("play.stop");
        }
    }

    TEST_CASE("editor_workspace - every menu title, menu item and dialog title reads in sentence case") {
        // 3.16.12, one rule for every label the kit draws, following the mockup ("Project settings", "AI session",
        // "Reset layout"): before, the File, Edit, Assets and Entity menus and the dialogs were in Title Case.
        editor_test::headless_editor editor = {};
        (void) editor.ok("scene.save");
        editor.context().user_settings().recentProjects.push_back(recent_project{editor.project_directory(), "Mine"});
        editor_workspace workspace = {};
        set_up(editor, workspace);
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        draw_frame(editor, workspace, scope);
        usize checked = 0;
        const auto check_open_menus = [&]() {
            const kit::frame_record &record = kit::current()->record();
            for (const kit::record_item &item : record.items()) {
                const bool label = item.kind == kit::widget_kind::MENU || item.kind == kit::widget_kind::MENU_ITEM ||
                  item.kind == kit::widget_kind::DIALOG;
                // A recent project's row is its name and its folder, not a label.
                if (!label || record.key_of(item) == "project") {
                    continue;
                }
                const std::string_view text = record.text_of(item);
                CAPTURE(text);
                CHECK(sentence_case(text));
                ++checked;
            }
        };
        for (const char *menu : {"File", "Edit", "Assets", "Entity", "Play", "Window", "Help"}) {
            CAPTURE(menu);
            (void) open_menu(editor, workspace, scope, menu);
            check_open_menus();
            close_menus(editor, workspace, scope);
        }
        for (const std::array<const char *, 2> &submenu : {
          std::array<const char *, 2>{"File", "Recent projects"}, std::array<const char *, 2>{"Edit", "Preferences"},
        }) {
            ImGuiWindow *popup = open_menu(editor, workspace, scope, submenu[0]);
            ImGui::ActivateItemByID(popup->GetID(submenu[1]));
            draw_frame(editor, workspace, scope);
            draw_frame(editor, workspace, scope);
            check_open_menus();
            close_menus(editor, workspace, scope);
        }
        for (const std::array<const char *, 3> &dialog : {
          std::array<const char *, 3>{"File", "Open project...", "open_project"},
          std::array<const char *, 3>{"File", "New project...", "new_project"},
          std::array<const char *, 3>{"File", "Open scene...", "open_scene"},
          std::array<const char *, 3>{"Assets", "Import...", "import_asset"},
          std::array<const char *, 3>{"Assets", "New folder...", "new_folder"},
          std::array<const char *, 3>{"Assets", "New material...", "new_material"},
          std::array<const char *, 3>{"Help", "About Conjure...", "about"},
        }) {
            CAPTURE(dialog[1]);
            click_menu(editor, workspace, scope, dialog[0], dialog[1]);
            REQUIRE(popup_open(editor, workspace, scope, dialog[2]));
            draw_frame(editor, workspace, scope);
            check_open_menus();
            press_escape(editor, workspace, scope);
        }
        // The unsaved-changes prompt and Save scene as.
        (void) editor.ok("entity.create", core::json::object({{"name", "Dirty"}}));
        click_menu(editor, workspace, scope, "File", "New scene");
        REQUIRE(popup_open(editor, workspace, scope, "unsaved_changes"));
        draw_frame(editor, workspace, scope);
        CHECK(find_text(kit::widget_kind::DIALOG, "Unsaved changes") != nullptr);
        check_open_menus();
        CHECK(checked > 40);
        // The panel whose title was in Title Case.
        CHECK(workspace.panels().find("ai_session") != nullptr);
        CHECK(workspace.panels().find("ai_session")->title == "AI session");
        CHECK_FALSE(sentence_case("Save Scene As..."));
        CHECK(sentence_case("About Conjure..."));
    }

    TEST_CASE("editor_workspace - File > Recent projects keeps each folder's end and stays within MENU_MAX_WIDTH") {
        // The phase 2 checkpoint's images: the full folders in the shortcut column made the submenu 1030 px wide.
        // Two folders alike but for their last names, too long for a row: each keeps the end that tells it apart.
        editor_test::headless_editor editor = {};
        const std::string common = "A:/" + std::string(150, 'p') + "/build/lane_a4/t";
        editor.context().user_settings().recentProjects.push_back(recent_project{common + "/grid_sweeper", "Grid"});
        editor.context().user_settings().recentProjects.push_back(recent_project{common + "/asteroids", "Rocks"});
        editor_workspace workspace = {};
        set_up(editor, workspace);
        imgui_frame_scope scope(math::vec2(1600.0f, 867.0f));
        editor_test::ui_kit uiKit;
        draw_frame(editor, workspace, scope);
        ImGuiWindow *file = open_menu(editor, workspace, scope, "File");
        ImGui::ActivateItemByID(file->GetID("Recent projects"));
        for (int frame = 0; frame < 3; ++frame) {
            draw_frame(editor, workspace, scope);
        }
        const ImGuiWindow *recent = ImGui::FindWindowByName("###Menu_01");
        REQUIRE(recent != nullptr);
        REQUIRE(recent->Active);
        const kit::token_set &tokens = uiKit.kit().tokens();
        CHECK(recent->Size.x <= kit::popup_px(kit::MENU_MAX_WIDTH, tokens));
        const std::string ellipsis = "\xE2\x80\xA6";
        std::vector<std::string> shown = {};
        for (u64 index = 0; index < 2; ++index) {
            const ImGuiID entry = ImHashStr("project", 0, ImHashData(&index, sizeof(index), recent->ID));
            const kit::record_item *item = kit::current()->record().find_id(entry);
            REQUIRE(item != nullptr);
            CHECK(item->bounds.max.x <= recent->Pos.x + recent->Size.x);
            shown.emplace_back(kit::current()->record().text_of(*item));
        }
        CHECK(shown[0] == "Grid A:/" + ellipsis + "/build/lane_a4/t/grid_sweeper");
        CHECK(shown[1] == "Rocks A:/" + ellipsis + "/build/lane_a4/t/asteroids");
        close_menus(editor, workspace, scope);
    }

    TEST_CASE("editor_workspace - File > Recent projects shows each folder muted, never as a faint hint") {
        // The v8 images: the folders were shortcut hints in faint (3.27 to 3.81:1), though a folder is what tells two
        // projects of one name apart. Each is its row's detail now, muted at rest (kit::menu_item_props::detail).
        editor_test::headless_editor editor = {};
        editor.context().user_settings().recentProjects.push_back(recent_project{"A:/games/grid", "Grid"});
        editor.context().user_settings().recentProjects.push_back(recent_project{"A:/games/grid2", "Grid"});
        editor_workspace workspace = {};
        set_up(editor, workspace);
        imgui_frame_scope scope(math::vec2(1600.0f, 867.0f));
        editor_test::ui_kit uiKit;
        testing::temp_directory fonts = {};
        uiKit.load_fonts(fonts.path());
        draw_frame(editor, workspace, scope);
        draw_frame(editor, workspace, scope);
        ImGuiWindow *file = open_menu(editor, workspace, scope, "File");
        ImGui::ActivateItemByID(file->GetID("Recent projects"));
        for (int frame = 0; frame < 3; ++frame) {
            draw_frame(editor, workspace, scope);
        }
        const ImGuiWindow *recent = ImGui::FindWindowByName("###Menu_01");
        REQUIRE(recent != nullptr);
        REQUIRE(recent->Active);
        const kit::token_set &tokens = uiKit.kit().tokens();
        const theme_colour muted = tokens.colour(kit::colour_token::MUTED);
        const theme_colour faint = tokens.colour(kit::colour_token::FAINT);
        REQUIRE(muted != faint);
        const usize folders = glyph_vertices("A:/games/grid") + glyph_vertices("A:/games/grid2");
        CHECK(editor_test::count_text_vertices(recent, muted) == folders);
        CHECK(editor_test::count_text_vertices(recent, faint) == 0);
        close_menus(editor, workspace, scope);
    }

    TEST_CASE("editor_workspace - a disabled menu-bar title is in the kit's disabled text and never opens") {
        // Without a project the Assets, Entity, Play and Window menus are disabled, every item in them being so (one
        // rule, 3.16.12): their titles are in the kit's disabled text, never ImGui's fade, and a disabled kit menu
        // never opens, not even on an activation by id.
        editor_test::headless_editor_options options = {};
        options.withProject = false;
        editor_test::headless_editor editor(options);
        REQUIRE_FALSE(editor.context().has_project());
        editor.context().user_settings().activeTheme = "High contrast";
        editor.context().sync_themes();
        editor_workspace workspace = {};
        workspace.create_default_panels(editor.context());
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        testing::temp_directory fonts = {};
        uiKit.load_fonts(fonts.path());
        draw_frame(editor, workspace, scope);
        draw_frame(editor, workspace, scope);
        const kit::token_set &tokens = uiKit.kit().tokens();
        const theme_colour disabled = tokens.colour(kit::colour_token::DISABLED_TEXT);
        const theme_colour text = tokens.colour(kit::colour_token::BODY_TEXT);
        REQUIRE(to_string(disabled) == "#898989");
        const theme_colour faded = faded_text(tokens);
        REQUIRE(faded.a < 255);

        const ImGuiWindow *bar = ImGui::FindWindowByName("##MainMenuBar");
        REQUIRE(bar != nullptr);
        const usize disabledTitles = glyph_vertices("Assets") + glyph_vertices("Entity") + glyph_vertices("Play") +
          glyph_vertices("Window");
        const usize enabledTitles = glyph_vertices("File") + glyph_vertices("Edit") + glyph_vertices("Help");
        CHECK(editor_test::count_text_vertices(bar, disabled) == disabledTitles);
        CHECK(editor_test::count_text_vertices(bar, text) == enabledTitles);
        CHECK(editor_test::count_vertices(bar, faded) == 0);

        // An activation by id opens nothing: no popup, in this frame or the next.
        ImGui::ActivateItemByID(ImHashStr("Assets", 0, ImHashStr("##MenuBar", 0, bar->ID)));
        draw_frame(editor, workspace, scope);
        CHECK(ImGui::GetCurrentContext()->OpenPopupStack.Size == 0);
        draw_frame(editor, workspace, scope);
        CHECK(ImGui::GetCurrentContext()->OpenPopupStack.Size == 0);

        // File > Recent projects with nothing in the list is a disabled submenu too, beside the scene and project items
        // that need a project.
        REQUIRE(editor.context().user_settings().recentProjects.empty());
        const ImGuiWindow *file = open_menu(editor, workspace, scope, "File");
        draw_frame(editor, workspace, scope);
        const usize items = glyph_vertices("Recent projects") + glyph_vertices("New scene") +
          glyph_vertices("Open scene...") + glyph_vertices("Save scene") + glyph_vertices("Ctrl+S") +
          glyph_vertices("Save scene as...") + glyph_vertices("Save project") + glyph_vertices("Export...");
        CHECK(editor_test::count_text_vertices(file, disabled) == items);
        CHECK(editor_test::count_vertices(file, disabled) > items);
        CHECK(editor_test::count_vertices(file, faded) == 0);
        press_escape(editor, workspace, scope);
        CHECK(ImGui::GetCurrentContext()->ColorStack.Size == 0);
        CHECK(ImGui::GetCurrentContext()->StyleVarStack.Size == 0);
    }

    TEST_CASE("regression - the global shortcuts wait while one of the workspace's dialogs is up") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Unsaved");
        editor_workspace workspace = {};
        set_up(editor, workspace);
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        draw_frame(editor, workspace, scope);
        workspace.request_new_scene(editor.context());
        REQUIRE(popup_open(editor, workspace, scope, "unsaved_changes"));
        ImGuiIO &io = ImGui::GetIO();
        // F5 behind the prompt does not start play under the action it holds.
        io.AddKeyEvent(ImGuiKey_F5, true);
        draw_frame(editor, workspace, scope);
        io.AddKeyEvent(ImGuiKey_F5, false);
        draw_frame(editor, workspace, scope);
        CHECK(editor.context().play().state() == play_state::EDITING);
        // Ctrl+Z does not change the scene the prompt asks about.
        io.AddKeyEvent(shortcut_modifier(), true);
        io.AddKeyEvent(ImGuiKey_Z, true);
        draw_frame(editor, workspace, scope);
        io.AddKeyEvent(ImGuiKey_Z, false);
        io.AddKeyEvent(shortcut_modifier(), false);
        draw_frame(editor, workspace, scope);
        CHECK_FALSE(editor.scene().find_guid(*core::uuid::parse(guid)).is_null());
        CHECK(workspace.unsaved_prompt_pending());
        CONJURE_REQUIRE_OK(workspace.resolve_unsaved_prompt(editor.context(), unsaved_choice::CANCEL));
        draw_frame(editor, workspace, scope);
        // With the prompt gone, F5 plays again.
        io.AddKeyEvent(ImGuiKey_F5, true);
        draw_frame(editor, workspace, scope);
        io.AddKeyEvent(ImGuiKey_F5, false);
        draw_frame(editor, workspace, scope);
        CHECK(editor.context().play().state() == play_state::PLAYING);
        (void) editor.ok("play.stop");
    }

    TEST_CASE("regression - the global shortcuts wait while the trust question is up") {
        // A protocol client's project.open of a folder nobody answered for raises the question over the open
        // project (D27). Behind it, Ctrl+S, F5 and Ctrl+Z must not save, play or change the scene it would replace.
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Unsaved");
        REQUIRE(editor.context().scene_dirty());
        REQUIRE(editor.context().undo().can_undo());
        const std::filesystem::path other = editor.project_directory() / "downloaded";
        editor_test::write_project(other, "downloaded");
        editor_workspace workspace = {};
        set_up(editor, workspace);
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        draw_frame(editor, workspace, scope);
        editor.context().set_trust_prompt_enabled(true);
        CHECK(editor.fail(
          "project.open",
          core::json::object({{"path", other.generic_string()}})
        ) == protocol_error_code::PROJECT_NOT_TRUSTED);
        REQUIRE(editor.context().trust_prompt().has_value());
        REQUIRE(popup_open(editor, workspace, scope, "trust_project"));
        ImGuiIO &io = ImGui::GetIO();
        const auto press = [&](ImGuiKey modifier, ImGuiKey pressed) {
            if (modifier != ImGuiKey_None) {
                io.AddKeyEvent(modifier, true);
            }
            io.AddKeyEvent(pressed, true);
            draw_frame(editor, workspace, scope);
            io.AddKeyEvent(pressed, false);
            if (modifier != ImGuiKey_None) {
                io.AddKeyEvent(modifier, false);
            }
            draw_frame(editor, workspace, scope);
        };
        press(shortcut_modifier(), ImGuiKey_S);
        CHECK(editor.context().scene_dirty());
        CHECK_FALSE(workspace.save_as_pending());
        press(ImGuiKey_None, ImGuiKey_F5);
        CHECK(editor.context().play().state() == play_state::EDITING);
        press(shortcut_modifier(), ImGuiKey_Z);
        CHECK_FALSE(editor.scene().find_guid(*core::uuid::parse(guid)).is_null());
        CHECK(editor.context().undo().can_undo());
        CHECK_FALSE(editor.context().undo().can_redo());
        CHECK(editor.context().trust_prompt().has_value());
        // Answered (Don't open), the question goes and F5 plays again.
        CHECK(workspace.answer_trust_prompt(editor.context(), false));
        draw_frame(editor, workspace, scope);
        press(ImGuiKey_None, ImGuiKey_F5);
        CHECK(editor.context().play().state() == play_state::PLAYING);
        (void) editor.ok("play.stop");
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Switching scenes and projects: the unsaved-changes prompt (F105)

    TEST_CASE("editor_workspace - opening a scene asks first while the scene has unsaved changes") {
        editor_test::headless_editor editor = {};
        (void) editor.create_entity("Saved");
        (void) editor.ok("scene.save");
        (void) editor.ok("scene.new", core::json::object({{"name", "other"}, {"path", "scenes/other.scene.json"}}));
        (void) editor.ok("scene.save");
        editor_workspace workspace = {};
        workspace.create_default_panels(editor.context());
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;

        // Clean: the scene opens at once.
        CONJURE_REQUIRE_OK(workspace.request_open_scene(editor.context(), editor_test::TEST_SCENE));
        CHECK_FALSE(workspace.unsaved_prompt_pending());
        CHECK(editor.context().scene_path() == editor_test::TEST_SCENE);

        // Dirty: the prompt holds the open; Cancel drops it and keeps the edit.
        (void) editor.create_entity("Unsaved");
        REQUIRE(editor.context().scene_dirty());
        CONJURE_REQUIRE_OK(workspace.request_open_scene(editor.context(), "scenes/other.scene.json"));
        CHECK(workspace.unsaved_prompt_pending());
        CHECK(editor.context().scene_path() == editor_test::TEST_SCENE);
        draw_frame(editor, workspace, scope);
        scope.begin_frame();
        CHECK(ImGui::IsPopupOpen("unsaved_changes"));
        scope.end_frame();
        CONJURE_REQUIRE_OK(workspace.resolve_unsaved_prompt(editor.context(), unsaved_choice::CANCEL));
        CHECK_FALSE(workspace.unsaved_prompt_pending());
        CHECK(editor.context().scene_dirty());
        draw_frame(editor, workspace, scope);
        scope.begin_frame();
        CHECK_FALSE(ImGui::IsPopupOpen("unsaved_changes"));
        scope.end_frame();
        CONJURE_CHECK_ERROR(
          workspace.resolve_unsaved_prompt(editor.context(), unsaved_choice::DISCARD),
          core::error_code::INVALID_STATE
        );

        // Save: the edit is written, then the other scene opens.
        CONJURE_REQUIRE_OK(workspace.request_open_scene(editor.context(), "scenes/other.scene.json"));
        CONJURE_REQUIRE_OK(workspace.resolve_unsaved_prompt(editor.context(), unsaved_choice::SAVE));
        CHECK(editor.context().scene_path() == "assets://scenes/other.scene.json");
        CHECK(editor_test::read_text_file(editor_test::test_scene_file(editor)).find("Unsaved") != std::string::npos);

        // Discard: the edit is lost.
        (void) editor.create_entity("Lost");
        CONJURE_REQUIRE_OK(workspace.request_open_scene(editor.context(), editor_test::TEST_SCENE));
        CONJURE_REQUIRE_OK(workspace.resolve_unsaved_prompt(editor.context(), unsaved_choice::DISCARD));
        CHECK(editor.context().scene_path() == editor_test::TEST_SCENE);
        const std::filesystem::path other = editor.project_directory() / "assets" / "scenes" / "other.scene.json";
        CHECK(editor_test::read_text_file(other).find("Lost") == std::string::npos);
    }

    TEST_CASE("regression - phase4a panels-1 a scene the Assets panel opens waits behind the unsaved-changes prompt") {
        editor_test::headless_editor editor = {};
        (void) editor.create_entity("Saved");
        (void) editor.ok("scene.save");
        (void) editor.ok("scene.new", core::json::object({{"name", "other"}, {"path", "scenes/other.scene.json"}}));
        (void) editor.ok("scene.save");
        editor_workspace workspace = {};
        workspace.create_default_panels(editor.context());
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        asset_browser_panel *browser =
          dynamic_cast<asset_browser_panel *>(workspace.find_panel(asset_browser_panel::REGISTRY_NAME));
        REQUIRE(browser != nullptr);
        draw_frame(editor, workspace, scope);

        // Dirty: a double click (or Enter, or Open scene) on another scene's row opens nothing yet; the prompt asks,
        // and Cancel keeps the edit and the undo stack.
        (void) editor.create_entity("Unsaved");
        REQUIRE(editor.context().scene_dirty());
        const usize undoSteps = editor.context().undo().size();
        CHECK(browser->open_asset(editor.context(), editor_test::TEST_SCENE, {}));
        draw_frame(editor, workspace, scope);
        CHECK(workspace.unsaved_prompt_pending());
        CHECK(editor.context().scene_path() == "assets://scenes/other.scene.json");
        CHECK(editor.context().scene_dirty());
        CHECK(editor.context().undo().size() == undoSteps);
        CONJURE_REQUIRE_OK(workspace.resolve_unsaved_prompt(editor.context(), unsaved_choice::CANCEL));
        draw_frame(editor, workspace, scope);
        CHECK(editor.context().scene_path() == "assets://scenes/other.scene.json");
        CHECK(editor.context().scene_dirty());
        // The request was taken once: it is not asked again.
        CHECK_FALSE(workspace.unsaved_prompt_pending());

        // Discard in the prompt opens it.
        CHECK(browser->open_asset(editor.context(), editor_test::TEST_SCENE, {}));
        draw_frame(editor, workspace, scope);
        CONJURE_REQUIRE_OK(workspace.resolve_unsaved_prompt(editor.context(), unsaved_choice::DISCARD));
        CHECK(editor.context().scene_path() == editor_test::TEST_SCENE);

        // Clean: it opens at once.
        CHECK(browser->open_asset(editor.context(), "assets://scenes/other.scene.json", {}));
        draw_frame(editor, workspace, scope);
        CHECK_FALSE(workspace.unsaved_prompt_pending());
        CHECK(editor.context().scene_path() == "assets://scenes/other.scene.json");

        // Playing: refused, and the message says why.
        (void) editor.ok("play.start");
        CHECK(browser->open_asset(editor.context(), editor_test::TEST_SCENE, {}));
        draw_frame(editor, workspace, scope);
        draw_frame(editor, workspace, scope);
        CHECK(editor.context().scene_path() == "assets://scenes/other.scene.json");
        bool said = false;
        for (const kit::record_item &item : kit::current()->record().items()) {
            said = said || kit::current()->record().text_of(item).find("Stop playing") != std::string_view::npos;
        }
        CHECK(said);
        (void) editor.ok("play.stop");
    }

    TEST_CASE("editor_workspace - Save in the prompt goes through Save scene as for a scene without a file") {
        editor_test::headless_editor editor = {};
        (void) editor.create_entity("Saved");
        (void) editor.ok("scene.save");
        (void) editor.ok("scene.new", core::json::object({{"name", "fresh"}}));
        (void) editor.create_entity("Fresh");
        REQUIRE(editor.context().scene_path().empty());
        REQUIRE(editor.context().scene_dirty());
        editor_workspace workspace = {};
        workspace.create_default_panels(editor.context());
        CONJURE_REQUIRE_OK(workspace.request_open_scene(editor.context(), editor_test::TEST_SCENE));
        CONJURE_REQUIRE_OK(workspace.resolve_unsaved_prompt(editor.context(), unsaved_choice::SAVE));
        // The scene needs a file first: Save scene as is up and the open still waits.
        CHECK(workspace.save_as_pending());
        CHECK(workspace.unsaved_prompt_pending());
        CHECK(editor.context().scene_path().empty());
        REQUIRE(workspace.save_scene_as(editor.context(), "scenes/fresh"));
        CHECK_FALSE(workspace.unsaved_prompt_pending());
        CHECK(editor.context().scene_path() == editor_test::TEST_SCENE);
        CHECK(std::filesystem::is_regular_file(editor.project_directory() / "assets" / "scenes" / "fresh.scene.json"));
    }

    TEST_CASE("editor_workspace - cancelling Save scene as drops what the prompt held") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("scene.new", core::json::object({{"name", "fresh"}}));
        (void) editor.create_entity("Fresh");
        editor_workspace workspace = {};
        workspace.create_default_panels(editor.context());
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        workspace.request_new_scene(editor.context());
        REQUIRE(workspace.unsaved_prompt_pending());
        CONJURE_REQUIRE_OK(workspace.resolve_unsaved_prompt(editor.context(), unsaved_choice::SAVE));
        draw_frame(editor, workspace, scope);
        draw_frame(editor, workspace, scope);
        REQUIRE(popup_open(editor, workspace, scope, "save_scene_as"));
        ImGui::GetIO().AddKeyEvent(ImGuiKey_Escape, true);
        draw_frame(editor, workspace, scope);
        ImGui::GetIO().AddKeyEvent(ImGuiKey_Escape, false);
        draw_frame(editor, workspace, scope);
        CHECK_FALSE(workspace.save_as_pending());
        CHECK_FALSE(workspace.unsaved_prompt_pending());
        CHECK(editor.context().scene().name() == "fresh");
    }

    TEST_CASE("editor_workspace - a failed save keeps the prompt up with the reason") {
        editor_test::headless_editor editor = {};
        (void) editor.create_entity("Unsaved");
        editor_workspace workspace = {};
        workspace.create_default_panels(editor.context());
        // The scene's folder is a file now: scene.save cannot write.
        const std::filesystem::path scenes = editor.project_directory() / "assets" / "scenes";
        std::filesystem::remove_all(scenes);
        {
            std::ofstream blocker(scenes, std::ios::binary | std::ios::trunc);
            REQUIRE(blocker.is_open());
        }
        workspace.request_new_scene(editor.context());
        REQUIRE(workspace.unsaved_prompt_pending());
        CHECK_FALSE(workspace.resolve_unsaved_prompt(editor.context(), unsaved_choice::SAVE).has_value());
        CHECK(workspace.unsaved_prompt_pending());
        CHECK_FALSE(workspace.dialog_problem().empty());
        CHECK(editor.context().scene_dirty());
        CONJURE_REQUIRE_OK(workspace.resolve_unsaved_prompt(editor.context(), unsaved_choice::CANCEL));
    }

    TEST_CASE("editor_workspace - New scene and Quit ask first while the scene has unsaved changes") {
        editor_test::headless_editor editor = {};
        editor_workspace workspace = {};
        workspace.create_default_panels(editor.context());
        // Clean: New scene happens at once.
        (void) editor.ok("scene.save");
        workspace.request_new_scene(editor.context());
        CHECK_FALSE(workspace.unsaved_prompt_pending());
        CHECK(editor.context().scene().name() == "Untitled");

        (void) editor.create_entity("Unsaved");
        workspace.request_quit(editor.context());
        CHECK(workspace.unsaved_prompt_pending());
        CONJURE_REQUIRE_OK(workspace.resolve_unsaved_prompt(editor.context(), unsaved_choice::CANCEL));
        CHECK_FALSE(editor.application().is_quit_requested());
        workspace.request_quit(editor.context());
        CONJURE_REQUIRE_OK(workspace.resolve_unsaved_prompt(editor.context(), unsaved_choice::DISCARD));
        CHECK(editor.application().is_quit_requested());
    }

    TEST_CASE("editor_workspace - nothing that replaces the scene is offered while playing") {
        editor_test::headless_editor editor = {};
        editor_workspace workspace = {};
        workspace.create_default_panels(editor.context());
        (void) editor.ok("play.start");
        CONJURE_CHECK_ERROR(
          workspace.request_open_scene(editor.context(), editor_test::TEST_SCENE),
          core::error_code::INVALID_STATE
        );
        CONJURE_CHECK_ERROR(
          workspace.request_open_project(editor.context(), editor.project_directory().generic_string()),
          core::error_code::INVALID_STATE
        );
        workspace.request_new_scene(editor.context());
        CHECK_FALSE(workspace.unsaved_prompt_pending());
        CHECK(editor.context().play().state() == play_state::PLAYING);
        CONJURE_CHECK_ERROR(workspace.request_open_scene(editor.context(), "  "), core::error_code::INVALID_ARGUMENT);
        (void) editor.ok("play.stop");
    }

    TEST_CASE("regression - Save in the prompt while playing stops play, keeps the pins and saves before the quit") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("scene.save");
        (void) editor.create_entity("Edited");
        editor_workspace workspace = {};
        workspace.create_default_panels(editor.context());
        (void) editor.ok("play.start");
        const std::string pinned = editor.create_entity("Pinned");
        (void) editor.ok("play.persist", core::json::object({{"entity", pinned}}));
        // Quit stays available while playing, and asks first.
        workspace.request_quit(editor.context());
        REQUIRE(workspace.unsaved_prompt_pending());
        CONJURE_REQUIRE_OK(workspace.resolve_unsaved_prompt(editor.context(), unsaved_choice::SAVE));
        CHECK(editor.context().play().state() == play_state::EDITING);
        CHECK_FALSE(workspace.unsaved_prompt_pending());
        CHECK_FALSE(editor.context().scene_dirty());
        const std::string saved = editor_test::read_text_file(editor_test::test_scene_file(editor));
        CHECK(saved.find("Edited") != std::string::npos);
        CHECK(saved.find("Pinned") != std::string::npos);
        CHECK(editor.application().is_quit_requested());
    }

    TEST_CASE("regression - Save in the prompt while paused stops play and goes through Save scene as") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("scene.new", core::json::object({{"name", "fresh"}}));
        (void) editor.create_entity("Fresh");
        editor_workspace workspace = {};
        workspace.create_default_panels(editor.context());
        (void) editor.ok("play.start");
        (void) editor.ok("play.pause");
        workspace.request_quit(editor.context());
        REQUIRE(workspace.unsaved_prompt_pending());
        CONJURE_REQUIRE_OK(workspace.resolve_unsaved_prompt(editor.context(), unsaved_choice::SAVE));
        // The scene needs a file: play stopped so Save scene as can open, and the quit waits for that save.
        CHECK(editor.context().play().state() == play_state::EDITING);
        CHECK(workspace.save_as_pending());
        CHECK(workspace.unsaved_prompt_pending());
        CHECK_FALSE(editor.application().is_quit_requested());
        REQUIRE(workspace.save_scene_as(editor.context(), "scenes/fresh"));
        CHECK(std::filesystem::is_regular_file(editor.project_directory() / "assets" / "scenes" / "fresh.scene.json"));
        CHECK(editor.application().is_quit_requested());
    }

    TEST_CASE("regression - an action held for Save scene as goes with a scene that closes, not with a later save") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("scene.new", core::json::object({{"name", "fresh"}}));
        (void) editor.create_entity("Fresh");
        editor_workspace workspace = {};
        workspace.create_default_panels(editor.context());
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        workspace.request_quit(editor.context());
        CONJURE_REQUIRE_OK(workspace.resolve_unsaved_prompt(editor.context(), unsaved_choice::SAVE));
        draw_frame(editor, workspace, scope);
        draw_frame(editor, workspace, scope);
        REQUIRE(popup_open(editor, workspace, scope, "save_scene_as"));
        REQUIRE(workspace.unsaved_prompt_pending());
        // The scene goes away while the dialog is up (an agent closes it): the dialog closes and the quit goes too.
        (void) editor.ok("scene.close", core::json::object({{"discard", true}}));
        draw_frame(editor, workspace, scope);
        draw_frame(editor, workspace, scope);
        CHECK_FALSE(workspace.save_as_pending());
        CHECK_FALSE(workspace.unsaved_prompt_pending());
        // A Save scene as much later saves, and nothing else happens.
        (void) editor.ok("scene.new", core::json::object({{"name", "later"}}));
        (void) editor.create_entity("Later");
        workspace.request_save_scene_as(editor.context());
        REQUIRE(workspace.save_scene_as(editor.context(), "scenes/later"));
        CHECK_FALSE(editor.application().is_quit_requested());
    }

    TEST_CASE("editor_workspace - closing the window asks first while the scene has unsaved changes") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("scene.save");
        editor_workspace workspace = {};
        workspace.create_default_panels(editor.context());
        // Nothing to ask: the window may close, and request_close itself quits nothing.
        CHECK_FALSE(workspace.request_close(editor.context()));
        CHECK_FALSE(workspace.unsaved_prompt_pending());
        CHECK_FALSE(editor.application().is_quit_requested());

        (void) editor.create_entity("Unsaved");
        CHECK(workspace.request_close(editor.context()));
        CHECK(workspace.unsaved_prompt_pending());
        // Asked again while the prompt is up: the window stays open and the prompt keeps asking.
        CHECK(workspace.request_close(editor.context()));
        CONJURE_REQUIRE_OK(workspace.resolve_unsaved_prompt(editor.context(), unsaved_choice::CANCEL));
        CHECK_FALSE(editor.application().is_quit_requested());
        CHECK(editor.context().scene_dirty());
        // Save writes the scene, then quits.
        CHECK(workspace.request_close(editor.context()));
        CONJURE_REQUIRE_OK(workspace.resolve_unsaved_prompt(editor.context(), unsaved_choice::SAVE));
        CHECK(editor_test::read_text_file(editor_test::test_scene_file(editor)).find("Unsaved") != std::string::npos);
        CHECK(editor.application().is_quit_requested());
    }

    TEST_CASE("editor_workspace - closing the window waits for Save scene as and lets a scene-less editor close") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("scene.new", core::json::object({{"name", "fresh"}}));
        editor_workspace workspace = {};
        workspace.create_default_panels(editor.context());
        workspace.request_save_scene_as(editor.context());
        REQUIRE(workspace.save_as_pending());
        // The dialog is up: the user answers it first, and no prompt is stacked over it.
        CHECK(workspace.request_close(editor.context()));
        CHECK_FALSE(workspace.unsaved_prompt_pending());
        REQUIRE(workspace.save_scene_as(editor.context(), "scenes/fresh"));
        (void) editor.ok("scene.close", core::json::object({{"discard", true}}));
        REQUIRE_FALSE(editor.context().has_scene());
        CHECK_FALSE(workspace.request_close(editor.context()));
        CHECK_FALSE(editor.application().is_quit_requested());
    }

    TEST_CASE("editor_workspace - Open project checks the folder and asks first while the scene has unsaved changes") {
        editor_test::headless_editor editor = {};
        testing::temp_directory other = {};
        CONJURE_REQUIRE_OK(other.write_text(
          "project.json",
          R"({"schema_version": 1, "name": "other", "assets_root": "assets"})"
        ));
        editor_workspace workspace = {};
        workspace.create_default_panels(editor.context());
        // What the user typed is checked before anything is sent.
        CONJURE_CHECK_ERROR(workspace.request_open_project(editor.context(), ""), core::error_code::INVALID_ARGUMENT);
        CONJURE_CHECK_ERROR(
          workspace.request_open_project(editor.context(), "relative/folder"),
          core::error_code::INVALID_ARGUMENT
        );
        CONJURE_CHECK_ERROR(
          workspace.request_open_project(editor.context(), (other.path() / "missing").generic_string()),
          core::error_code::NOT_FOUND
        );
        (void) editor.create_entity("Unsaved");
        editor.trust_project(other.path());
        CONJURE_REQUIRE_OK(workspace.request_open_project(editor.context(), other.path().generic_string()));
        CHECK(workspace.unsaved_prompt_pending());
        REQUIRE(editor.context().host() != nullptr);
        CHECK_FALSE(editor.context().host()->has_pending_project_open());
        CONJURE_REQUIRE_OK(workspace.resolve_unsaved_prompt(editor.context(), unsaved_choice::DISCARD));
        CHECK(editor.context().host()->has_pending_project_open());
        editor.pump();
        REQUIRE(editor.context().project() != nullptr);
        CHECK(editor.context().project()->description().name == "other");
    }

    TEST_CASE("regression - File > Open project of an untrusted project closes on the trust question, not an error") {
        // The Open project dialog kept PROJECT_NOT_TRUSTED as its problem line (and ImGui closed it under the trust
        // question anyway). In a window the question is the answer: the dialog's Open succeeds, nothing opens until
        // Trust and open, and Don't open leaves the project that is open.
        editor_test::headless_editor editor = {};
        const std::filesystem::path other = editor.project_directory() / "downloaded";
        editor_test::write_project(other, "downloaded");
        editor_workspace workspace = {};
        set_up(editor, workspace);
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        draw_frame(editor, workspace, scope);
        editor.context().set_trust_prompt_enabled(true);
        CONJURE_CHECK_OK(workspace.request_open_project(editor.context(), other.generic_string()));
        REQUIRE(editor.context().trust_prompt().has_value());
        CHECK_FALSE(editor.application().has_pending_project_open());
        CHECK(popup_open(editor, workspace, scope, "trust_project"));
        SUBCASE("Trust and open opens it") {
            CHECK(workspace.answer_trust_prompt(editor.context(), true));
            CHECK(editor.application().has_pending_project_open());
            editor.pump(1);
            CHECK(editor.context().project()->description().name == "downloaded");
        }
        SUBCASE("Don't open keeps the project that is open") {
            CHECK(workspace.answer_trust_prompt(editor.context(), false));
            CHECK_FALSE(editor.application().has_pending_project_open());
            CHECK(editor.context().project()->description().name == "editor_test");
        }
        // Where nobody can be asked, the refusal is the dialog's problem.
        editor.context().set_trust_prompt_enabled(false);
        const std::filesystem::path third = editor.project_directory() / "third";
        editor_test::write_project(third, "third");
        CONJURE_CHECK_ERROR(
          workspace.request_open_project(editor.context(), third.generic_string()),
          protocol_error_code::PROJECT_NOT_TRUSTED
        );
        CHECK_FALSE(editor.context().trust_prompt().has_value());
    }

    TEST_CASE("editor_workspace - New project creates the project and opens it") {
        editor_test::headless_editor editor = {};
        testing::temp_directory parent = {};
        editor_workspace workspace = {};
        workspace.create_default_panels(editor.context());
        CONJURE_CHECK_ERROR(
          workspace.request_create_project(editor.context(), parent.path().generic_string(), ""),
          core::error_code::INVALID_ARGUMENT
        );
        CONJURE_CHECK_ERROR(
          workspace.request_create_project(editor.context(), parent.path().generic_string(), "bad:name"),
          core::error_code::INVALID_ARGUMENT
        );
        CONJURE_REQUIRE_OK(workspace.request_create_project(
          editor.context(),
          parent.path().generic_string(),
          "Made From UI"
        ));
        CHECK(std::filesystem::is_regular_file(parent.path() / "Made From UI" / "project.json"));
        editor.pump();
        REQUIRE(editor.context().project() != nullptr);
        CHECK(editor.context().project()->description().name == "Made From UI");
        CONJURE_CHECK_ERROR(
          workspace.request_create_project(editor.context(), parent.path().generic_string(), "Made From UI"),
          core::error_code::ALREADY_EXISTS
        );
    }

    TEST_CASE("editor_workspace - every dialog draws for several frames") {
        editor_test::headless_editor editor = {};
        (void) editor.create_entity("Unsaved");
        editor_workspace workspace = {};
        set_up(editor, workspace);
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        draw_frame(editor, workspace, scope);
        // The prompt, closed by an action that works.
        workspace.request_new_scene(editor.context());
        for (int frame = 0; frame < 3; ++frame) {
            draw_frame(editor, workspace, scope);
        }
        scope.begin_frame();
        CHECK(ImGui::IsPopupOpen("unsaved_changes"));
        scope.end_frame();
        CONJURE_REQUIRE_OK(workspace.resolve_unsaved_prompt(editor.context(), unsaved_choice::DISCARD));
        for (int frame = 0; frame < 3; ++frame) {
            draw_frame(editor, workspace, scope);
        }
        scope.begin_frame();
        CHECK_FALSE(ImGui::IsPopupOpen("unsaved_changes"));
        scope.end_frame();
        CHECK(editor.context().scene().name() == "Untitled");

        // The prompt again, then the message an action that fails leaves behind: the scene to open is not there.
        (void) editor.create_entity("Unsaved again");
        CONJURE_REQUIRE_OK(workspace.request_open_scene(editor.context(), "scenes/missing.scene.json"));
        REQUIRE(popup_open(editor, workspace, scope, "unsaved_changes"));
        CHECK_FALSE(workspace.resolve_unsaved_prompt(editor.context(), unsaved_choice::DISCARD).has_value());
        for (int frame = 0; frame < 3; ++frame) {
            CHECK(popup_open(editor, workspace, scope, "message"));
        }
        CHECK_FALSE(popup_open(editor, workspace, scope, "unsaved_changes"));
        CHECK_FALSE(workspace.unsaved_prompt_pending());
        CHECK(editor.context().scene().name() == "Untitled");
        press_escape(editor, workspace, scope);
        CHECK_FALSE(popup_open(editor, workspace, scope, "message"));
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // The kit's menus and dialogs (04b 3.16.11, phase 2)

    TEST_CASE("editor_workspace - the menu bar is the kit's: menu_bar_height tall, kit titles, the toolbar under it") {
        editor_test::headless_editor editor = {};
        editor_workspace workspace = {};
        set_up(editor, workspace);
        imgui_frame_scope scope(math::vec2(1600.0f, 867.0f));
        editor_test::ui_kit uiKit;
        for (const f32 scale : {1.0f, 1.5f}) {
            CAPTURE(scale);
            uiKit.kit().apply_theme(editor.context().themes().active(), scale);
            draw_frame(editor, workspace, scope);
            draw_frame(editor, workspace, scope);
            const f32 height = kit::menu_bar_height(uiKit.kit().tokens());
            CHECK(height == doctest::Approx(scale == 1.0f ? 27.0f : 41.0f));
            const ImGuiWindow *bar = ImGui::FindWindowByName("##MainMenuBar");
            REQUIRE(bar != nullptr);
            CHECK(bar->Size.y == doctest::Approx(height));
            const ImGuiWindow *toolbar = ImGui::FindWindowByName(toolbar_panel::WINDOW_NAME);
            REQUIRE(toolbar != nullptr);
            CHECK(toolbar->Pos.y == doctest::Approx(height));
            // Seven titles, left to right, as kit rows keyed by their labels; the bar a CONTAINER.
            const kit::frame_record &record = uiKit.kit().record();
            REQUIRE(record.find("menu_bar") != nullptr);
            CHECK(record.find("menu_bar")->kind == kit::widget_kind::CONTAINER);
            f32 right = 0.0f;
            for (const char *title : {"File", "Edit", "Assets", "Entity", "Play", "Window", "Help"}) {
                CAPTURE(title);
                const kit::record_item *item = record.find(title);
                REQUIRE(item != nullptr);
                CHECK(item->kind == kit::widget_kind::MENU);
                CHECK(record.text_of(*item) == title);
                CHECK(item->bounds.min.x > right);
                right = item->bounds.max.x;
            }
        }
    }

    TEST_CASE("editor_workspace - the unsaved-changes prompt's Save, Discard and Cancel act when clicked") {
        editor_test::headless_editor editor = {};
        (void) editor.create_entity("Saved");
        (void) editor.ok("scene.save");
        const std::filesystem::path file = editor.project_directory() / "assets" / "scenes" / "test.scene.json";
        editor_workspace workspace = {};
        set_up(editor, workspace);
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        draw_frame(editor, workspace, scope);

        // Cancel: nothing happens, the change stays.
        (void) editor.create_entity("Unsaved");
        workspace.request_new_scene(editor.context());
        // A dialog's first frame is measured, not shown: the second shows it.
        REQUIRE(popup_open(editor, workspace, scope, "unsaved_changes"));
        REQUIRE(popup_open(editor, workspace, scope, "unsaved_changes"));
        // The question names the scene, and the row is Save (the default), Discard, Cancel, right-aligned.
        const kit::frame_record &record = kit::current()->record();
        const kit::record_item *save = record.find_id(dialog_item("unsaved_changes", "confirm"));
        const kit::record_item *discard = record.find_id(dialog_item("unsaved_changes", "alternative"));
        const kit::record_item *cancel = record.find_id(dialog_item("unsaved_changes", "cancel"));
        REQUIRE(save != nullptr);
        REQUIRE(discard != nullptr);
        REQUIRE(cancel != nullptr);
        CHECK(kit::current()->record().text_of(*save) == "Save");
        CHECK(save->fill == kit::colour_token::ACCENT_FILL);
        CHECK(save->bounds.max.x < discard->bounds.min.x);
        CHECK(discard->bounds.max.x < cancel->bounds.min.x);
        CHECK(find_text(
          kit::widget_kind::LABEL,
          "The scene 'scenes/test.scene.json' has unsaved changes. Save them before you go on?"
        ) != nullptr);
        click_dialog_button(editor, workspace, scope, "unsaved_changes", "cancel");
        CHECK_FALSE(workspace.unsaved_prompt_pending());
        CHECK_FALSE(popup_open(editor, workspace, scope, "unsaved_changes"));
        CHECK(editor.context().scene_dirty());

        // Save: the scene is saved, then the new scene is made.
        workspace.request_new_scene(editor.context());
        REQUIRE(popup_open(editor, workspace, scope, "unsaved_changes"));
        REQUIRE(popup_open(editor, workspace, scope, "unsaved_changes"));
        click_dialog_button(editor, workspace, scope, "unsaved_changes", "confirm");
        CHECK_FALSE(popup_open(editor, workspace, scope, "unsaved_changes"));
        CHECK(editor_test::read_text_file(file).find("Unsaved") != std::string::npos);
        CHECK(editor.context().scene().name() == "Untitled");

        // Discard: the change goes, the scene is opened as asked.
        (void) editor.create_entity("Dropped");
        CONJURE_REQUIRE_OK(workspace.request_open_scene(editor.context(), editor_test::TEST_SCENE));
        REQUIRE(popup_open(editor, workspace, scope, "unsaved_changes"));
        REQUIRE(popup_open(editor, workspace, scope, "unsaved_changes"));
        click_dialog_button(editor, workspace, scope, "unsaved_changes", "alternative");
        CHECK_FALSE(popup_open(editor, workspace, scope, "unsaved_changes"));
        CHECK(editor.context().scene_path() == editor_test::TEST_SCENE);
        CHECK_FALSE(editor.context().scene_dirty());
    }

    TEST_CASE("editor_workspace - Save scene as saves the typed path on Enter, and Cancel drops it") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("scene.new", core::json::object({{"name", "Untitled"}}));
        (void) editor.create_entity("Kept");
        editor_workspace workspace = {};
        set_up(editor, workspace);
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        draw_frame(editor, workspace, scope);
        workspace.request_save_scene_as(editor.context());
        REQUIRE(popup_open(editor, workspace, scope, "save_scene_as"));
        REQUIRE(popup_open(editor, workspace, scope, "save_scene_as"));
        // The field holds the suggested path, in MONO, and has the keyboard as the dialog appears, its whole text
        // selected, so typing replaces it; the title is the dialog's.
        const ImGuiID pathId = dialog_item("save_scene_as", "##path");
        const kit::record_item *path = kit::current()->record().find_id(pathId);
        REQUIRE(path != nullptr);
        CHECK(path->role == kit::type_role::MONO);
        CHECK(workspace.save_as_path() == "scenes/Untitled");
        CHECK(ImGui::GetActiveID() == pathId);
        const ImGuiInputTextState *state = ImGui::GetInputTextState(pathId);
        REQUIRE(state != nullptr);
        CHECK(std::string_view(state->TextA.Data, static_cast<usize>(state->TextLen)) == "scenes/Untitled");
        CHECK(state->HasSelection());
        CHECK(find_text(kit::widget_kind::DIALOG, "Save scene as") != nullptr);
        // Cancel: nothing saved, the dialog gone.
        click_dialog_button(editor, workspace, scope, "save_scene_as", "cancel");
        CHECK_FALSE(workspace.save_as_pending());
        CHECK_FALSE(popup_open(editor, workspace, scope, "save_scene_as"));
        CHECK(editor.context().scene_path().empty());
        // Again, a path typed and Enter: saved there.
        workspace.request_save_scene_as(editor.context());
        REQUIRE(popup_open(editor, workspace, scope, "save_scene_as"));
        type_into_dialog(editor, workspace, scope, "save_scene_as", "path", "scenes/typed", true);
        CHECK_FALSE(workspace.save_as_pending());
        CHECK(editor.context().scene_path() == "assets://scenes/typed.scene.json");
        CHECK_FALSE(popup_open(editor, workspace, scope, "save_scene_as"));
        // A path the command refuses keeps the dialog up with the reason under the field.
        workspace.request_save_scene_as(editor.context());
        REQUIRE(popup_open(editor, workspace, scope, "save_scene_as"));
        type_into_dialog(editor, workspace, scope, "save_scene_as", "path", "   ", true);
        CHECK(workspace.save_as_pending());
        CHECK_FALSE(workspace.save_as_error().empty());
        CHECK(popup_open(editor, workspace, scope, "save_scene_as"));
        CHECK(find_text(kit::widget_kind::LABEL, workspace.save_as_error()) != nullptr);
    }

    TEST_CASE("editor_workspace - a dialog's first field has the keyboard as it opens, which one Escape closes") {
        editor_test::headless_editor editor = {};
        editor_workspace workspace = {};
        set_up(editor, workspace);
        imgui_frame_scope scope(math::vec2(1600.0f, 867.0f));
        editor_test::ui_kit uiKit;
        draw_frame(editor, workspace, scope);
        const std::array<std::array<const char *, 4>, 5> dialogs = {{
            {"File", "Open project...", "open_project", "##folder"},
            {"File", "New project...", "new_project", "##name"},
            {"Assets", "Import...", "import_asset", "##file"},
            {"Assets", "New folder...", "new_folder", "##path"},
            {"Assets", "New material...", "new_material", "##path"},
        }};
        for (const std::array<const char *, 4> &dialog : dialogs) {
            CAPTURE(dialog[2]);
            click_menu(editor, workspace, scope, dialog[0], dialog[1]);
            REQUIRE(popup_open(editor, workspace, scope, dialog[2]));
            CHECK(ImGui::GetActiveID() == dialog_item(dialog[2], dialog[3]));
            // Nothing typed, nothing to put back: one Escape closes the dialog, as it would without the edit.
            press_escape(editor, workspace, scope);
            CHECK_FALSE(popup_open(editor, workspace, scope, dialog[2]));
        }
    }

    TEST_CASE("editor_workspace - typing goes into the first field at once, Enter confirms, Escape reverts it first") {
        editor_test::headless_editor editor = {};
        editor_workspace workspace = {};
        set_up(editor, workspace);
        imgui_frame_scope scope(math::vec2(1600.0f, 867.0f));
        editor_test::ui_kit uiKit;
        draw_frame(editor, workspace, scope);
        ImGuiIO &io = ImGui::GetIO();
        // New folder: its path typed straight away and Enter, which commits it and confirms.
        click_menu(editor, workspace, scope, "Assets", "New folder...");
        REQUIRE(popup_open(editor, workspace, scope, "new_folder"));
        io.AddInputCharactersUTF8("typed_folder");
        draw_frame(editor, workspace, scope);
        io.AddKeyEvent(ImGuiKey_Enter, true);
        draw_frame(editor, workspace, scope);
        io.AddKeyEvent(ImGuiKey_Enter, false);
        draw_frame(editor, workspace, scope);
        CHECK_FALSE(popup_open(editor, workspace, scope, "new_folder"));
        CHECK(workspace.dialog_problem().empty());
        CHECK(std::filesystem::is_directory(editor.project_directory() / "assets" / "typed_folder"));
        // New material: a text typed, then Escape puts the field's text back and keeps the dialog; a second closes it.
        click_menu(editor, workspace, scope, "Assets", "New material...");
        REQUIRE(popup_open(editor, workspace, scope, "new_material"));
        io.AddInputCharactersUTF8("abandoned");
        draw_frame(editor, workspace, scope);
        press_escape(editor, workspace, scope);
        CHECK(popup_open(editor, workspace, scope, "new_material"));
        CHECK(ImGui::GetActiveID() == 0);
        press_escape(editor, workspace, scope);
        CHECK_FALSE(popup_open(editor, workspace, scope, "new_material"));
        CHECK_FALSE(std::filesystem::exists(editor.project_directory() / "assets" / "abandoned"));
    }

    TEST_CASE("editor_workspace - a long message wraps inside its dialog, which keeps its width") {
        editor_test::headless_editor editor = {};
        (void) editor.create_entity("Unsaved");
        editor_workspace workspace = {};
        set_up(editor, workspace);
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        draw_frame(editor, workspace, scope);
        // A scene that is not there, behind the prompt: Discard runs the open, whose failure becomes the message.
        const std::string missing = "scenes/" + std::string(120, 'm') + ".scene.json";
        CONJURE_REQUIRE_OK(workspace.request_open_scene(editor.context(), missing));
        REQUIRE(popup_open(editor, workspace, scope, "unsaved_changes"));
        CHECK_FALSE(workspace.resolve_unsaved_prompt(editor.context(), unsaved_choice::DISCARD).has_value());
        REQUIRE(popup_open(editor, workspace, scope, "message"));
        REQUIRE(popup_open(editor, workspace, scope, "message"));
        const ImGuiWindow *dialog = dialog_window("message");
        // The least width at 100 %: the path, one word wider than the dialog, ends in an ellipsis instead.
        CHECK(dialog->Size.x == doctest::Approx(420.0f));
        const kit::record_item *text = nullptr;
        for (const kit::record_item &item : kit::current()->record().items()) {
            if (item.kind == kit::widget_kind::LABEL &&
                kit::current()->record().text_of(item).find(std::string(120, 'm')) != std::string::npos) {
                text = &item;
            }
        }
        REQUIRE(text != nullptr);
        CHECK(text->bounds.width() <= 420.0f - 24.0f);
        const f32 line = uiKit.kit().metrics().measure(kit::type_role::BODY, "M").y;
        CHECK(text->bounds.height() >= line * 2.0f);
        CHECK(text->bounds.max.x <= dialog->Pos.x + dialog->Size.x);
        // OK closes it.
        click_dialog_button(editor, workspace, scope, "message", "confirm");
        CHECK_FALSE(popup_open(editor, workspace, scope, "message"));
    }

    TEST_CASE("editor_workspace - a message's glyphs stay inside its dialog's padding, a word too wide cut short") {
        editor_test::headless_editor editor = {};
        (void) editor.create_entity("Unsaved");
        editor_workspace workspace = {};
        set_up(editor, workspace);
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        testing::temp_directory fonts = {};
        uiKit.load_fonts(fonts.path());
        draw_frame(editor, workspace, scope);
        const std::string missing = "scenes/" + std::string(120, 'm') + ".scene.json";
        CONJURE_REQUIRE_OK(workspace.request_open_scene(editor.context(), missing));
        REQUIRE(popup_open(editor, workspace, scope, "unsaved_changes"));
        CHECK_FALSE(workspace.resolve_unsaved_prompt(editor.context(), unsaved_choice::DISCARD).has_value());
        REQUIRE(popup_open(editor, workspace, scope, "message"));
        REQUIRE(popup_open(editor, workspace, scope, "message"));
        const ImGuiWindow *dialog = dialog_window("message");
        const theme_colour body = uiKit.kit().tokens().colour(kit::colour_token::BODY_TEXT);
        const kit::rect glyphs = kit_test::vertex_bounds(*dialog->DrawList, body);
        REQUIRE_FALSE(glyphs.empty());
        // The text ends at the padding: the path's line is cut there, and ImGui's clip (half the padding further on)
        // is never what stops it.
        CHECK(glyphs.max.x <= dialog->Pos.x + dialog->Size.x - 12.0f + 0.5f);
        CHECK(glyphs.min.x >= dialog->Pos.x + 12.0f - 0.5f);
    }

    TEST_CASE("editor_workspace - a dialog its answer ends is closed in the frame it is answered") {
        editor_test::headless_editor editor = {};
        (void) editor.create_entity("Unsaved");
        editor_workspace workspace = {};
        set_up(editor, workspace);
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        draw_frame(editor, workspace, scope);
        workspace.request_new_scene(editor.context());
        REQUIRE(popup_open(editor, workspace, scope, "unsaved_changes"));
        REQUIRE(popup_open(editor, workspace, scope, "unsaved_changes"));
        // Escape is the prompt's Cancel: the answer ends the prompt, and its popup is gone by the end of that frame
        // (ImGui would drop it only a frame later, as no longer submitted), so nothing behind it waits a frame more.
        ImGui::GetIO().AddKeyEvent(ImGuiKey_Escape, true);
        CHECK_FALSE(popup_open(editor, workspace, scope, "unsaved_changes"));
        CHECK_FALSE(workspace.unsaved_prompt_pending());
        ImGui::GetIO().AddKeyEvent(ImGuiKey_Escape, false);
        draw_frame(editor, workspace, scope);
        CHECK(ImGui::GetCurrentContext()->OpenPopupStack.Size == 0);
    }

    TEST_CASE("editor_workspace - a pinned list row selects its entity and brings the Inspector forward, open or not") {
        editor_test::headless_editor editor = {};
        const std::string thing = editor.create_entity("Thing");
        imgui_frame_scope scope(math::vec2(1600.0f, 867.0f));
        editor_test::ui_kit uiKit;
        editor_workspace workspace = {};
        set_up(editor, workspace);
        for (int frame = 0; frame < 3; ++frame) {
            draw_frame(editor, workspace, scope);
        }
        const ImGuiWindow *inspector = panel_window("inspector");
        const ImGuiWindow *settings = panel_window("project_settings");
        REQUIRE(inspector != nullptr);
        REQUIRE(settings != nullptr);
        REQUIRE(inspector->DockNode != nullptr);
        REQUIRE(inspector->DockNode == settings->DockNode);
        (void) editor.ok("play.start");
        (void) editor.ok("play.persist", core::json::object({{"entity", thing}, {"path", "transform.position"}}));
        editor.context().selection().clear();
        const auto choose_first_row = [&]() {
            // The pill, by id, then the list's only row.
            const kit::record_item *pill = nullptr;
            for (const kit::record_item &item : uiKit.kit().record().items()) {
                if (item.kind == kit::widget_kind::BUTTON && uiKit.kit().record().key_of(item) == "persist") {
                    pill = &item;
                }
            }
            REQUIRE(pill != nullptr);
            ImGui::ActivateItemByID(pill->id);
            draw_frame(editor, workspace, scope);
            draw_frame(editor, workspace, scope);
            const std::vector<const kit::record_item *> rows = list_rows();
            REQUIRE(rows.size() == 1);
            CHECK(uiKit.kit().record().text_of(*rows[0]).starts_with("Thing > Transform > Position"));
            ImGui::ActivateItemByID(rows[0]->id);
            for (int frame = 0; frame < 3; ++frame) {
                draw_frame(editor, workspace, scope);
            }
        };

        // Project settings in front of the Inspector, as the user may leave it: the row brings the Inspector forward.
        CHECK(workspace.show_panel("project_settings"));
        draw_frame(editor, workspace, scope);
        draw_frame(editor, workspace, scope);
        REQUIRE(settings->DockNode->VisibleWindow == settings);
        choose_first_row();
        REQUIRE(editor.context().selection().size() == 1);
        CHECK(editor.context().selection().primary().to_string() == thing);
        CHECK(inspector->DockNode->VisibleWindow == inspector);

        // Closed, the Inspector is opened again in its place, and in front.
        editor.context().selection().clear();
        workspace.find_panel("inspector")->set_open(false);
        draw_frame(editor, workspace, scope);
        choose_first_row();
        CHECK(editor.context().selection().primary().to_string() == thing);
        REQUIRE(workspace.find_panel("inspector")->is_open());
        REQUIRE(inspector->DockNode != nullptr);
        CHECK(inspector->DockNode == settings->DockNode);
        CHECK(inspector->DockNode->VisibleWindow == inspector);
        (void) editor.ok("play.stop");
    }

    TEST_CASE("editor_workspace - a pinned list row sends the Inspector to the pinned field, opened and lit") {
        // 04b 3.16.11, phase 3: the row's click also scrolls the inspector to the pin, opening a collapsed section on
        // the way, and lights the row in the persist tone; a gone entity's row has nothing to scroll to.
        editor_test::headless_editor editor = {};
        const std::string thing = editor.create_entity("Thing");
        const std::string other = editor.create_entity("Other");
        (void) editor.ok("component.add", core::json::object({{"entity", thing}, {"type", "sprite"}}));
        imgui_frame_scope scope(math::vec2(1600.0f, 867.0f));
        editor_test::ui_kit uiKit;
        editor_workspace workspace = {};
        set_up(editor, workspace);
        (void) editor.ok("selection.set", core::json::object({{"entities", core::json::array({thing})}}));
        for (int frame = 0; frame < 3; ++frame) {
            draw_frame(editor, workspace, scope);
        }
        inspector_panel *inspector = dynamic_cast<inspector_panel *>(workspace.find_panel("inspector"));
        REQUIRE(inspector != nullptr);
        const kit::frame_record &record = uiKit.kit().record();
        const auto find = [&](kit::widget_kind kind, std::string_view key) -> const kit::record_item * {
            for (const kit::record_item &item : record.items()) {
                if (item.kind == kind && record.key_of(item) == key) {
                    return &item;
                }
            }
            return nullptr;
        };
        // The transform collapsed, as the user may leave it.
        const kit::record_item *transform = find(kit::widget_kind::SECTION, "conjure.scene.local_transform");
        REQUIRE(transform != nullptr);
        ImGui::ActivateItemByID(transform->id);
        draw_frame(editor, workspace, scope);
        draw_frame(editor, workspace, scope);
        REQUIRE(find(kit::widget_kind::PROPERTY_ROW, "/position") == nullptr);

        (void) editor.ok("play.start");
        (void) editor.ok("play.persist", core::json::object({{"entity", thing}, {"path", "transform.position"}}));
        (void) editor.ok("play.persist", core::json::object({{"entity", other}}));
        (void) editor.ok("selection.set", core::json::object({{"entities", core::json::array({other})}}));
        draw_frame(editor, workspace, scope);
        const auto choose_row = [&](usize index) {
            const kit::record_item *pill = find(kit::widget_kind::BUTTON, "persist");
            REQUIRE(pill != nullptr);
            ImGui::ActivateItemByID(pill->id);
            draw_frame(editor, workspace, scope);
            draw_frame(editor, workspace, scope);
            const std::vector<const kit::record_item *> rows = list_rows();
            REQUIRE(rows.size() == 2);
            ImGui::ActivateItemByID(rows[index]->id);
            draw_frame(editor, workspace, scope);
            draw_frame(editor, workspace, scope);
        };
        choose_row(0);
        REQUIRE(editor.context().selection().primary().to_string() == thing);
        // The section opened on the way, and the field's row is the one lit.
        const kit::record_item *position = find(kit::widget_kind::PROPERTY_ROW, "/position");
        REQUIRE(position != nullptr);
        CHECK(inspector->reveal().highlighted() == position->id);
        CHECK(inspector->reveal().strength(position->id, ImGui::GetTime()) == 1.0f);
        // The entity pin's row lights the entity block.
        choose_row(1);
        REQUIRE(editor.context().selection().primary().to_string() == other);
        const kit::record_item *block = record.find(inspector_panel::ENTITY_BLOCK_KEY);
        REQUIRE(block != nullptr);
        CHECK(inspector->reveal().highlighted() == block->id);

        // A pin whose entity is gone: its row goes nowhere, and asks the Inspector for nothing.
        (void) editor.ok("entity.destroy", core::json::object({{"entity", thing}}));
        const u32 before = inspector->reveal().highlighted();
        choose_row(0);
        CHECK_FALSE(inspector->reveal().pending());
        CHECK(inspector->reveal().highlighted() == before);
        CHECK(editor.context().selection().primary().to_string() == other);
        (void) editor.ok("play.stop");
    }

    TEST_CASE("editor_workspace - every menu and a submenu: zero canary and stock items in six themes, 100 and 150 % "
      "[kit_conformance]") {
        editor_test::headless_editor editor = {};
        (void) editor.create_entity("Selected");
        editor.context().user_settings().recentProjects.push_back(
          recent_project{editor.project_directory() / "other", "Other"}
        );
        editor_workspace workspace = {};
        set_up(editor, workspace);
        imgui_frame_scope scope(math::vec2(1600.0f, 867.0f));
        editor_test::ui_kit uiKit;
        draw_frame(editor, workspace, scope);
        // The panels not migrated yet draw stock widgets: closed, only the bars, the menus and the dialogs remain.
        for (const panel_descriptor &descriptor : workspace.panels().descriptors()) {
            if (editor_panel *panel = workspace.find_panel(descriptor.name); panel != nullptr) {
                panel->set_open(false);
            }
        }
        draw_frame(editor, workspace, scope);
        kit_test::kit_probe_scope probe;
        // The global style is COMPAT outside the migrated surfaces: the bar and its menus are drawn under the canary,
        // or the zero counts below could not fail.
        canary_coverage_probe coverage;
        const auto check_clean = [&]() {
            probe.reset();
            coverage.reset();
            draw_frame(editor, workspace, scope);
            CHECK(kit_test::canary_vertices() == 0);
            CHECK(probe.stock_items() == 0);
            CHECK(probe.kit_items() > 0);
            CHECK(uiKit.kit().canary_warnings() == 0);
            CHECK(coverage.covered > 0);
            CHECK(coverage.uncovered == 0);
        };
        for (const std::string_view name : THEMES) {
            editor.context().user_settings().activeTheme = std::string(name);
            editor.context().sync_themes();
            for (const f32 scale : {1.0f, 1.5f}) {
                CAPTURE(name);
                CAPTURE(scale);
                uiKit.kit().apply_theme(editor.context().themes().active(), scale);
                for (const char *menu : {"File", "Edit", "Assets", "Entity", "Play", "Window", "Help"}) {
                    CAPTURE(menu);
                    (void) open_menu(editor, workspace, scope, menu);
                    check_clean();
                    press_escape(editor, workspace, scope);
                }
                // A submenu open beside its menu: Edit > Preferences, with its checked item.
                ImGuiWindow *edit = open_menu(editor, workspace, scope, "Edit");
                ImGui::ActivateItemByID(edit->GetID("Preferences"));
                draw_frame(editor, workspace, scope);
                draw_frame(editor, workspace, scope);
                REQUIRE(ImGui::FindWindowByName("###Menu_01") != nullptr);
                CHECK(ImGui::FindWindowByName("###Menu_01")->Active);
                check_clean();
                press_escape(editor, workspace, scope);
                press_escape(editor, workspace, scope);
            }
        }
    }

    TEST_CASE("editor_workspace - every dialog: zero canary and zero stock items in six themes at 100 and 150 % "
      "[kit_conformance]") {
        const std::array<std::array<const char *, 3>, 7> dialogs = {{
            {"File", "Open project...", "open_project"},
            {"File", "New project...", "new_project"},
            {"File", "Open scene...", "open_scene"},
            {"Assets", "Import...", "import_asset"},
            {"Assets", "New folder...", "new_folder"},
            {"Assets", "New material...", "new_material"},
            {"Help", "About Conjure...", "about"},
        }};
        editor_test::headless_editor editor = {};
        (void) editor.ok("scene.save");
        editor_workspace workspace = {};
        set_up(editor, workspace);
        imgui_frame_scope scope(math::vec2(1600.0f, 867.0f));
        editor_test::ui_kit uiKit;
        draw_frame(editor, workspace, scope);
        for (const panel_descriptor &descriptor : workspace.panels().descriptors()) {
            if (editor_panel *panel = workspace.find_panel(descriptor.name); panel != nullptr) {
                panel->set_open(false);
            }
        }
        draw_frame(editor, workspace, scope);
        kit_test::kit_probe_scope probe;
        // The dialogs are drawn under the canary, or the zero counts below could not fail.
        canary_coverage_probe coverage;
        const auto check_clean = [&]() {
            probe.reset();
            coverage.reset();
            draw_frame(editor, workspace, scope);
            CHECK(kit_test::canary_vertices() == 0);
            CHECK(probe.stock_items() == 0);
            CHECK(probe.kit_items() > 0);
            CHECK(uiKit.kit().canary_warnings() == 0);
            CHECK(coverage.covered > 0);
            CHECK(coverage.uncovered == 0);
        };
        for (const std::string_view name : THEMES) {
            editor.context().user_settings().activeTheme = std::string(name);
            editor.context().sync_themes();
            for (const f32 scale : {1.0f, 1.5f}) {
                CAPTURE(name);
                CAPTURE(scale);
                uiKit.kit().apply_theme(editor.context().themes().active(), scale);
                for (const std::array<const char *, 3> &dialog : dialogs) {
                    CAPTURE(dialog[2]);
                    click_menu(editor, workspace, scope, dialog[0], dialog[1]);
                    REQUIRE(popup_open(editor, workspace, scope, dialog[2]));
                    check_clean();
                    press_escape(editor, workspace, scope);
                }
                // Open scene's list open over its dialog.
                click_menu(editor, workspace, scope, "File", "Open scene...");
                REQUIRE(popup_open(editor, workspace, scope, "open_scene"));
                ImGui::ActivateItemByID(dialog_item("open_scene", "scene"));
                draw_frame(editor, workspace, scope);
                draw_frame(editor, workspace, scope);
                CHECK(list_rows().size() == 1);
                check_clean();
                press_escape(editor, workspace, scope);
                press_escape(editor, workspace, scope);
                // Save scene as, the unsaved-changes prompt with a problem, and the message.
                workspace.request_save_scene_as(editor.context());
                REQUIRE(popup_open(editor, workspace, scope, "save_scene_as"));
                check_clean();
                press_escape(editor, workspace, scope);
                (void) editor.create_entity("Unsaved");
                CONJURE_REQUIRE_OK(workspace.request_open_scene(editor.context(), "scenes/missing.scene.json"));
                REQUIRE(popup_open(editor, workspace, scope, "unsaved_changes"));
                check_clean();
                CHECK_FALSE(workspace.resolve_unsaved_prompt(editor.context(), unsaved_choice::DISCARD).has_value());
                REQUIRE(popup_open(editor, workspace, scope, "message"));
                check_clean();
                press_escape(editor, workspace, scope);
                CHECK_FALSE(popup_open(editor, workspace, scope, "message"));
            }
        }
    }

    TEST_CASE("support - wrap_line_end breaks a text at the last space that fits, never inside a word") {
        // Fixed metrics: every character of BODY (12 px) advances 7.2 px.
        const kit::fixed_text_metrics metrics;
        const auto end_of = [&](std::string_view text, f32 width) {
            return support::wrap_line_end(text, width, kit::type_role::BODY, metrics);
        };
        CHECK(end_of("", 100.0f) == 0);
        CHECK(end_of("one two three", 1000.0f) == 13);
        // "one two" is 50.4 px, "one two three" 93.6 px.
        CHECK(end_of("one two three", 60.0f) == 7);
        CHECK(end_of("one two three", 50.4f) == 7);
        CHECK(end_of("one two three", 50.3f) == 3);
        // A word wider than the line is the line.
        CHECK(end_of("abcdefghij klm", 10.0f) == 10);
        CHECK(end_of("abcdefghij", 0.0f) == 10);
        // Spaces: between words kept inside a line, after the last word not counted, alone nothing.
        CHECK(end_of("one   two", 1000.0f) == 9);
        CHECK(end_of("one two   ", 1000.0f) == 7);
        CHECK(end_of("   ", 1000.0f) == 0);
        // A line break ends the line; one at the start is an empty line.
        CHECK(end_of("one\ntwo", 1000.0f) == 3);
        CHECK(end_of("one two\nthree", 50.3f) == 3);
        CHECK(end_of("\ntwo", 1000.0f) == 0);
        // Characters, not bytes, are measured: "été" is three wide.
        CHECK(end_of("\xC3\xA9t\xC3\xA9 x", 7.2f * 3.0f) == 5);
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Without a project

    TEST_CASE("editor_workspace - without a project the start screen replaces the dockspace and the panels") {
        editor_test::headless_editor_options options = {};
        options.withProject = false;
        editor_test::headless_editor editor(options);
        REQUIRE_FALSE(editor.context().has_project());
        editor_workspace workspace = {};
        workspace.create_default_panels(editor.context());
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        for (int frame = 0; frame < 3; ++frame) {
            draw_frame(editor, workspace, scope);
        }
        CHECK(workspace.frames_drawn() == 3);
        CHECK(ImGui::FindWindowByName(start_screen::WINDOW_NAME) != nullptr);
        CHECK(ImGui::FindWindowByName(status_bar::WINDOW_NAME) != nullptr);
        CHECK(ImGui::FindWindowByName(toolbar_panel::WINDOW_NAME) == nullptr);
        CHECK(ImGui::DockBuilderGetNode(static_cast<ImGuiID>(editor_workspace::dockspace_id())) == nullptr);
        CHECK(panel_window("hierarchy") == nullptr);
        CHECK(panel_window("viewport") == nullptr);
        CHECK(workspace.default_layouts_built() == 0);
        // The status bar still reports.
        CHECK(workspace.status().segment(status_segment::SCENE) == "No scene");
    }

    TEST_CASE("editor_workspace - without a project the trust question is asked over the start screen") {
        // A windowed editor started with an untrusted --project starts without it and asks (D27).
        editor_test::headless_editor_options options = {};
        options.withProject = false;
        editor_test::headless_editor editor(options);
        REQUIRE_FALSE(editor.context().has_project());
        editor_workspace workspace = {};
        workspace.create_default_panels(editor.context());
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        draw_frame(editor, workspace, scope);
        CHECK_FALSE(popup_open(editor, workspace, scope, "trust_project"));
        editor.context().set_trust_prompt_enabled(true);
        REQUIRE(editor.context().raise_trust_prompt(std::filesystem::current_path() / "downloaded"));
        // It stays up across frames until somebody answers.
        CHECK(popup_open(editor, workspace, scope, "trust_project"));
        CHECK(popup_open(editor, workspace, scope, "trust_project"));
        CHECK(ImGui::FindWindowByName(start_screen::WINDOW_NAME) != nullptr);
        CHECK(workspace.answer_trust_prompt(editor.context(), false));
        CHECK_FALSE(popup_open(editor, workspace, scope, "trust_project"));
        CHECK_FALSE(editor.context().has_project());
    }
    TEST_CASE("editor_workspace - Edit > Preferences > Themes... opens the Theme editor, on the start screen too") {
        for (const bool withProject : {true, false}) {
            CAPTURE(withProject);
            editor_test::headless_editor_options options = {};
            options.withProject = withProject;
            editor_test::headless_editor editor(options);
            editor_workspace workspace = {};
            workspace.create_default_panels(editor.context());
            imgui_frame_scope scope{};
            editor_test::ui_kit uiKit;
            draw_frame(editor, workspace, scope);
            REQUIRE(workspace.find_panel(theme_editor_panel::REGISTRY_NAME) == nullptr);
            click_submenu(editor, workspace, scope, "Edit", "Preferences", "Themes...");
            const editor_panel *panel = workspace.find_panel(theme_editor_panel::REGISTRY_NAME);
            REQUIRE(panel != nullptr);
            CHECK(panel->is_open());
            draw_frame(editor, workspace, scope);
            CHECK(ImGui::FindWindowByName("###theme_editor") != nullptr);
        }
    }

    TEST_CASE("editor_workspace - Edit > Preferences > Code ligatures switches the setting and saves it") {
        editor_test::headless_editor editor = {};
        // The menu sends editor.preferences.set from the UI client, as Themes... sends editor.theme.set (D2): a
        // wrapper around the registered handler sees every request the menu makes.
        command_registry &registry = editor.context().registry();
        const command_descriptor *registered = registry.find("editor.preferences.set");
        REQUIRE(registered != nullptr);
        command_descriptor counted = *registered;
        std::vector<bool> requested = {};
        counted.handler = [original = registered->handler, &requested](command_invocation &invocation) {
            requested.push_back(invocation.args["codeLigatures"].as_bool(true));
            return original(invocation);
        };
        REQUIRE(registry.remove("editor.preferences.set"));
        CONJURE_REQUIRE_OK(registry.add(std::move(counted)));

        editor_workspace workspace = {};
        workspace.create_default_panels(editor.context());
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        draw_frame(editor, workspace, scope);
        REQUIRE(editor.context().user_settings().codeLigatures);
        click_submenu(editor, workspace, scope, "Edit", "Preferences", "Code ligatures");
        CHECK(requested == std::vector<bool>{false});
        CHECK_FALSE(editor.context().user_settings().codeLigatures);
        const user_settings_load saved = load_user_settings(editor.user_config_directory());
        CHECK(saved.state == user_settings_state::LOADED);
        CHECK_FALSE(saved.settings.codeLigatures);
        click_submenu(editor, workspace, scope, "Edit", "Preferences", "Code ligatures");
        CHECK(requested == std::vector<bool>{false, true});
        CHECK(editor.context().user_settings().codeLigatures);
        CHECK(load_user_settings(editor.user_config_directory()).settings.codeLigatures);

        // A settings file that cannot be written (a folder in its place): one warning, and the switch lasts for the
        // session.
        const std::filesystem::path file = editor.user_config_directory() / USER_SETTINGS_FILE_NAME;
        std::error_code error = {};
        REQUIRE(std::filesystem::remove(file, error));
        REQUIRE(std::filesystem::create_directories(file, error));
        editor.log().clear();
        click_submenu(editor, workspace, scope, "Edit", "Preferences", "Code ligatures");
        CHECK(requested == std::vector<bool>{false, true, false});
        CHECK_FALSE(editor.context().user_settings().codeLigatures);
        usize warnings = 0;
        for (const testing::captured_log_entry &entry : editor.log().entries()) {
            if (entry.level == core::log_level::WARN && entry.text.find("code ligatures") != std::string::npos) {
                ++warnings;
            }
        }
        CHECK(warnings == 1);
        CHECK(editor.log().contains(core::log_level::WARN, "the code ligatures setting could not be saved"));
        CHECK(std::filesystem::is_directory(file));
    }

    TEST_CASE("editor_workspace - the menu bar shows the theme's title chrome over the flat menu colour") {
        editor_test::headless_editor editor = {};
        editor_workspace workspace = {};
        workspace.create_default_panels(editor.context());
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        draw_frame(editor, workspace, scope);
        const ImGuiWindow *bar = ImGui::FindWindowByName("##MainMenuBar");
        REQUIRE(bar != nullptr);
        const theme_fill &title = editor.context().themes().active().chrome.title;
        REQUIRE(title.kind == theme_fill_kind::FLAT);
        CHECK(editor_test::count_vertices(bar, title.colour) >= 4);
        // A gradient title (Deep Ocean: left to right, dark at both ends).
        editor.context().user_settings().activeTheme = "Deep Ocean";
        editor.context().sync_themes();
        draw_frame(editor, workspace, scope);
        const theme_fill &ocean = editor.context().themes().active().chrome.title;
        REQUIRE(ocean.kind == theme_fill_kind::LINEAR);
        CHECK(editor_test::count_vertices(bar, ocean.stops[1].colour) >= 2);
    }

    TEST_CASE("editor_workspace - show_panel opens a panel and brings its tab to the front of its node") {
        editor_test::headless_editor editor = {};
        imgui_frame_scope scope(math::vec2(1600.0f, 867.0f));
        editor_test::ui_kit uiKit;
        editor_workspace workspace = {};
        set_up(editor, workspace);
        for (int frame = 0; frame < 3; ++frame) {
            draw_frame(editor, workspace, scope);
        }
        const ImGuiWindow *inspector = panel_window("inspector");
        const ImGuiWindow *settings = panel_window("project_settings");
        REQUIRE(inspector != nullptr);
        REQUIRE(settings != nullptr);
        REQUIRE(inspector->DockNode != nullptr);
        REQUIRE(inspector->DockNode == settings->DockNode);
        // Project settings in front of the Inspector, as the user may leave it.
        CHECK(workspace.show_panel("project_settings"));
        CHECK(workspace.panel_to_show() == "project_settings");
        draw_frame(editor, workspace, scope);
        CHECK(workspace.panel_to_show().empty());
        draw_frame(editor, workspace, scope);
        REQUIRE(settings->DockNode->VisibleWindow == settings);
        // The Inspector comes forward.
        CHECK(workspace.show_panel("inspector"));
        draw_frame(editor, workspace, scope);
        draw_frame(editor, workspace, scope);
        CHECK(inspector->DockNode->VisibleWindow == inspector);
        // Closed, it is opened again, in its place, and in front.
        workspace.find_panel("inspector")->set_open(false);
        draw_frame(editor, workspace, scope);
        CHECK(workspace.show_panel("inspector"));
        CHECK(workspace.find_panel("inspector")->is_open());
        draw_frame(editor, workspace, scope);
        draw_frame(editor, workspace, scope);
        REQUIRE(inspector->DockNode != nullptr);
        CHECK(inspector->DockNode == settings->DockNode);
        CHECK(inspector->DockNode->VisibleWindow == inspector);
        // An unknown panel is refused and asks for nothing.
        CHECK_FALSE(workspace.show_panel("no_such_panel"));
        CHECK(workspace.panel_to_show().empty());
        // A request waits for a panel hidden before it draws.
        CHECK(workspace.show_panel("history"));
        workspace.find_panel("history")->set_open(false);
        draw_frame(editor, workspace, scope);
        CHECK(workspace.panel_to_show() == "history");
    }

    TEST_CASE("editor_workspace - a panel's tab menu is drawn under the canary, so a stock widget in it would show "
      "[kit_conformance]") {
        editor_test::headless_editor editor = {};
        editor_workspace workspace = {};
        set_up(editor, workspace);
        imgui_frame_scope scope(math::vec2(1600.0f, 867.0f));
        editor_test::ui_kit uiKit;
        draw_frame(editor, workspace, scope);
        // The Export panel alone (drawn with the kit), afloat under ImGui's own title bar: no chrome font here.
        for (const panel_descriptor &descriptor : workspace.panels().descriptors()) {
            if (editor_panel *panel = workspace.find_panel(descriptor.name); panel != nullptr) {
                panel->set_open(false);
            }
        }
        REQUIRE(workspace.open_panel("export"));
        for (int frame = 0; frame < 3; ++frame) {
            draw_frame(editor, workspace, scope);
        }
        const ImGuiWindow *window = panel_window("export");
        REQUIRE(window != nullptr);
        const ImVec2 title = window->TitleBarRect().GetCenter();
        ImGuiIO &io = ImGui::GetIO();
        scope.set_mouse(math::vec2(title.x, title.y), false);
        draw_frame(editor, workspace, scope);
        io.AddMouseButtonEvent(ImGuiMouseButton_Right, true);
        draw_frame(editor, workspace, scope);
        io.AddMouseButtonEvent(ImGuiMouseButton_Right, false);
        draw_frame(editor, workspace, scope);
        draw_frame(editor, workspace, scope);
        REQUIRE(ImGui::GetCurrentContext()->OpenPopupStack.Size == 1);
        canary_coverage_probe coverage;
        const bool hooksBefore = GImGui->TestEngineHookItems;
        GImGui->TestEngineHookItems = true;
        draw_frame(editor, workspace, scope);
        GImGui->TestEngineHookItems = hooksBefore;
        CHECK(all_recorded("close").size() == 1);
        CHECK(coverage.covered > 0);
        CHECK(coverage.uncovered == 0);
        CHECK(kit_test::canary_vertices() == 0);
    }
}

TEST_SUITE("editor/ui/editor_workspace") {
    TEST_CASE("regression - phase5 real window the Save scene as hint is true with or without .scene.json") {
        // The real-window run: the hint said ".scene.json is added" over a field pre-filled with the scene's path,
        // which already ends in .scene.json. It says what happens either way now, and a path typed with the suffix
        // or without it is saved under one .scene.json.
        editor_test::headless_editor editor = {};
        editor_workspace workspace = {};
        workspace.create_default_panels(editor.context());
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        REQUIRE_FALSE(editor.context().scene_path().empty());
        workspace.request_save_scene_as(editor.context());
        REQUIRE(workspace.save_as_pending());
        CHECK(workspace.save_as_path().ends_with(".scene.json"));
        for (int frame = 0; frame < 3; ++frame) {
            draw_frame(editor, workspace, scope);
        }
        const kit::frame_record &record = uiKit.kit().record();
        bool hinted = false;
        bool added = false;
        for (const kit::record_item &item : record.items()) {
            if (item.kind != kit::widget_kind::LABEL) {
                continue;
            }
            hinted = hinted || record.text_of(item) == editor_workspace::SAVE_AS_HINT;
            added = added || record.text_of(item).find("is added") != std::string_view::npos;
        }
        CHECK(hinted);
        CHECK_FALSE(added);
        REQUIRE(workspace.save_scene_as(editor.context(), "scenes/with.scene.json"));
        CHECK(editor.context().scene_path() == "assets://scenes/with.scene.json");
        workspace.request_save_scene_as(editor.context());
        REQUIRE(workspace.save_as_pending());
        REQUIRE(workspace.save_scene_as(editor.context(), "scenes/without"));
        CHECK(editor.context().scene_path() == "assets://scenes/without.scene.json");
    }
}
