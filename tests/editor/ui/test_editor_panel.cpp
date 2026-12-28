#include "conjure/testing/doctest.h"

#include "conjure/testing/temp_directory.h"

#include "editor_test_support.h"

#include "kit/support/kit_test_support.h"
#include "ui/draw_test_support.h"
#include "ui/module_test_support.h"

#include "editor/kit/item_probe.h"
#include "editor/kit/typography.h"
#include "editor/ui/module_compat.h"

#include "conjure/core/json/document.h"
#include "conjure/core/log.h"
#include "conjure/core/uuid.h"
#include "conjure/editor/kit/containers.h"
#include "conjure/editor/kit/controls.h"
#include "conjure/editor/kit/kit_context.h"
#include "conjure/editor/kit/record.h"
#include "conjure/editor/kit/tokens.h"
#include "conjure/editor/kit/widget.h"
#include "conjure/editor/editor_module_consumer.h"
#include "conjure/editor/kit_panel_desc.h"
#include "conjure/editor/panel_desc.h"
#include "conjure/editor/theme.h"
#include "conjure/editor/ui/editor_panel.h"
#include "conjure/editor/ui/editor_workspace.h"
#include "conjure/editor/ui/imgui_frame_scope.h"
#include "conjure/editor/ui/panels/theme_editor_panel.h"
#include "conjure/modules/module_manager.h"
#include "conjure/scene/hierarchy.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// editor_panel.h: the panel base class and the panel registry, and the panels in the workspace with the widget kit's
// dock chrome (docs/design/04b_editor_widget_kit.md 3.16.8, path 1, measured against the phase 0 pass criteria): every
// tab bar is exactly the TAB_BAR height docked and floating, ImGui draws no ink in a tab bar (narrow, shrunk tabs too),
// layouts restore by the ### identity and a badge change does not churn the layout file, tabs reorder, undock and dock
// with the docking preview, floating nodes get the chrome font at NewFrame, header actions work and win the hover, the
// decoration shows in the frame it is published and sizes its tab from the next, and every panel draws with the new
// draw_contents(context, shell).

using namespace conjure;
using namespace conjure::editor;
using namespace conjure::editor::ui;

namespace {
    class counting_panel final : public editor_panel {
        private:
            int *mDraws = nullptr;
            int *mUpdates = nullptr;

        public:
            counting_panel(int *draws, int *updates) :
                editor_panel("Counting"),
                mDraws(draws),
                mUpdates(updates) {}

            ~counting_panel() override = default;

        public:
            void draw_contents(editor_context &, kit::panel_shell &) override {
                ++*mDraws;
            }

            void update(editor_context &) override {
                ++*mUpdates;
            }
    };

    void module_draw(void *imguiContext, void *userData) {
        (void) imguiContext;
        ++*static_cast<int *>(userData);
    }

    /// <summary>
    /// What a hand-built kit panel's callback saw.
    /// </summary>
    struct kit_draw_log {
        int draws = 0;
        kit::panel_shell *shell = nullptr;
        bool visible = false;
    };

    void kit_module_draw(kit::panel_shell *shell, void *userData) {
        kit_draw_log &log = *static_cast<kit_draw_log *>(userData);
        ++log.draws;
        log.shell = shell;
        log.visible = shell != nullptr && shell->visible();
    }

    /// <summary>
    /// A module consumer's panel entry as the consumer copies a legacy panel_desc.
    /// </summary>
    [[nodiscard]] module_panel_entry legacy_entry(std::string_view title, int *draws) {
        module_panel_entry entry = {};
        entry.owner = "plugin";
        entry.title = std::string(title);
        entry.name = "plugin." + entry.title;
        entry.record = module_panel_record::LEGACY;
        entry.legacy.draw = &module_draw;
        entry.legacy.userData = draws;
        return entry;
    }

    /// <summary>
    /// A module consumer's panel entry as the consumer copies a kit_panel_desc.
    /// </summary>
    [[nodiscard]] module_panel_entry kit_entry(std::string_view name, kit_draw_log *log) {
        module_panel_entry entry = {};
        entry.owner = "plugin";
        entry.name = "plugin." + std::string(name);
        entry.title = "Kit tool";
        entry.icon = "play.play";
        entry.record = module_panel_record::KIT;
        entry.kit.draw = &kit_module_draw;
        entry.kit.userData = log;
        return entry;
    }

    /*-----------------------------------------------------------------------*/
    // The dock chrome in a workspace

    // The mockup's editor area (3.16.3: 1600 x 867 under the operating system's caption).
    const math::vec2 DISPLAY = math::vec2(1600.0f, 867.0f);

    // The registry name of decorated_panel in a bench's workspace.
    constexpr std::string_view DECORATED = "decorated";

    // The panels the default layout docks (3.14).
    constexpr std::string_view DEFAULT_PANELS[] = {
        "viewport", "game", "hierarchy", "inspector", "assets", "persist", "console",
    };

    // The canary (3.16.7): magenta, the alpha the kit gives it; Text and TextDisabled take it too, since nothing ImGui
    // draws in a tab bar may be text.
    constexpr ImU32 MAGENTA_RGB = IM_COL32(255, 0, 255, 0);
    constexpr ImU32 RGB_MASK = IM_COL32(255, 255, 255, 0);
    const ImVec4 CANARY_TEXT = ImVec4(1.0f, 0.0f, 1.0f, 254.0f / 255.0f);

    [[nodiscard]] bool is_magenta(ImU32 colour) noexcept {
        return (colour & RGB_MASK) == MAGENTA_RGB && (colour >> IM_COL32_A_SHIFT) != 0;
    }

    [[nodiscard]] ImU32 packed(const kit::token_set &tokens, kit::colour_token token) noexcept {
        const theme_colour &colour = tokens.colour(token);
        return IM_COL32(colour.r, colour.g, colour.b, colour.a);
    }

    /*-----------------------------------------------------------------------*/
    // Module panels (3.16.9)

    /// <summary>
    /// The canary vertices of a window's draw list.
    /// </summary>
    [[nodiscard]] usize magenta_vertices(const ImGuiWindow &window) noexcept {
        usize count = 0;
        for (const ImDrawVert &vertex : window.DrawList->VtxBuffer) {
            count += is_magenta(vertex.col) ? 1u : 0u;
        }
        return count;
    }

    /// <summary>
    /// A loaded plugin module's panel entry by registry name, from the editor's module consumer.
    /// </summary>
    [[nodiscard]] module_panel_entry plugin_entry(editor_test::headless_editor &editor, std::string_view name) {
        for (const module_panel_entry &entry : editor.context().module_consumer().panels()) {
            if (entry.name == name) {
                return entry;
            }
        }
        FAIL("no module panel named " << name);
        return {};
    }

    /// <summary>
    /// The stock items the consumer last noted for a module panel.
    /// </summary>
    [[nodiscard]] u32 noted_stock_items(editor_test::headless_editor &editor, std::string_view name) {
        return plugin_entry(editor, name).stockItems;
    }

    /// <summary>
    /// A loaded plugin's module panel made through a registry, as the workspace makes it: registered under its name.
    /// </summary>
    [[nodiscard]] std::unique_ptr<editor_panel> make_plugin_panel(
      editor_test::headless_editor &editor,
      panel_registry &registry,
      std::string_view name
    ) {
        registry.add_module_panel(plugin_entry(editor, name));
        const panel_descriptor *descriptor = registry.find(name);
        REQUIRE(descriptor != nullptr);
        std::unique_ptr<editor_panel> panel = descriptor->create();
        REQUIRE(panel != nullptr);
        panel->set_registry_name(name);
        panel->set_open(true);
        return panel;
    }

    // Where a module panel drawn on its own floats: large enough that ImGui clips none of its items (a clipped item
    // is not registered, so the stock-item counter would not see it).
    const ImVec2 MODULE_PANEL_POS = ImVec2(20.0f, 20.0f);
    const ImVec2 MODULE_PANEL_SIZE = ImVec2(640.0f, 480.0f);

    /// <summary>
    /// Draws a panel in one kit frame of its own, its window at MODULE_PANEL_POS and MODULE_PANEL_SIZE.
    /// </summary>
    void draw_panel_frame(editor_test::headless_editor &editor, imgui_frame_scope &scope, editor_panel &panel) {
        scope.begin_frame();
        {
            const editor_test::kit_frame frame(editor.context());
            ImGui::SetNextWindowPos(MODULE_PANEL_POS);
            ImGui::SetNextWindowSize(MODULE_PANEL_SIZE);
            panel.draw(editor.context());
        }
        scope.end_frame();
    }

    /// <summary>
    /// The window a panel drew last.
    /// </summary>
    [[nodiscard]] const ImGuiWindow &panel_window(const editor_panel &panel) {
        const ImGuiWindow *window = ImGui::FindWindowByName(std::string(panel.window_name()).c_str());
        REQUIRE(window != nullptr);
        return *window;
    }

    /// <summary>
    /// The COMPAT look of a stock widget colour (ImGui's name without "ImGuiCol_") in a kit context's tokens.
    /// </summary>
    [[nodiscard]] theme_colour compat_colour(const kit::kit_context &kit, std::string_view name) {
        for (const kit::stock_colour &entry : kit::stock_colours()) {
            if (entry.name == name) {
                return kit::resolve_stock_colour(entry, kit.tokens(), kit::stock_style::COMPAT);
            }
        }
        FAIL("no stock colour named " << name);
        return {};
    }

    /// <summary>
    /// A panel whose tab decoration and header actions a test sets, and which counts its draws and presses.
    /// </summary>
    class decorated_panel final : public editor_panel {
        private:
            std::vector<std::string> mActions = {};
            std::vector<std::string> mPressed = {};
            std::string mIcon = {};
            std::string mBadge = {};
            kit::tone mTone = kit::tone::PERSIST;
            u32 mDraws = 0;
            bool mDot = false;
            bool mUnsaved = false;
            bool mActionsDisabled = false;

        public:
            decorated_panel() :
                editor_panel("Decorated") {}

            ~decorated_panel() override = default;

        public:
            [[nodiscard]] std::string_view icon() const noexcept override {
                return mIcon;
            }

            void decorate(editor_context &, kit::panel_shell &shell) override {
                if (!mBadge.empty()) {
                    shell.set_badge(mBadge, mTone);
                }
                shell.set_status_dot(mDot);
                shell.set_unsaved(mUnsaved);
            }

            void draw_contents(editor_context &, kit::panel_shell &shell) override {
                ++mDraws;
                mPressed.clear();
                const kit::disabled_scope disabled(mActionsDisabled);
                for (const std::string &key : mActions) {
                    if (shell.header_action(key, "action.add", "Add " + key)) {
                        mPressed.push_back(key);
                    }
                }
            }

            void set_icon(std::string icon) {
                mIcon = std::move(icon);
            }

            void set_badge(std::string badge, kit::tone emphasis = kit::tone::PERSIST) {
                mBadge = std::move(badge);
                mTone = emphasis;
            }

            void set_dot(bool dot) noexcept {
                mDot = dot;
            }

            void set_unsaved(bool unsaved) noexcept {
                mUnsaved = unsaved;
            }

            void set_actions(std::vector<std::string> actions) {
                mActions = std::move(actions);
            }

            void set_actions_disabled(bool disabled) noexcept {
                mActionsDisabled = disabled;
            }

            [[nodiscard]] u32 draws() const noexcept {
                return mDraws;
            }

            [[nodiscard]] bool pressed(std::string_view key) const {
                return std::find(mPressed.begin(), mPressed.end(), key) != mPressed.end();
            }
    };

    struct ink_count {
        usize magenta = 0;
        usize total = 0;
    };

    /// <summary>
    /// The vertices of a draw list inside a rectangle shrunk by half a pixel (so a neighbour's edge stays out).
    /// </summary>
    [[nodiscard]] ink_count ink_in(const ImRect &rect, const ImDrawList &list) {
        ink_count count = {};
        const ImRect inner(rect.Min.x + 0.5f, rect.Min.y + 0.5f, rect.Max.x - 0.5f, rect.Max.y - 0.5f);
        for (const ImDrawVert &vertex : list.VtxBuffer) {
            if (!inner.Contains(vertex.pos)) {
                continue;
            }
            ++count.total;
            count.magenta += is_magenta(vertex.col) ? 1u : 0u;
        }
        return count;
    }

    /// <summary>
    /// A node's bar: across the node, as tall as ImGui laid its tab bar out.
    /// </summary>
    [[nodiscard]] ImRect bar_of(const ImGuiDockNode &node) {
        REQUIRE(node.TabBar != nullptr);
        return ImRect(node.Pos.x, node.TabBar->BarRect.Min.y, node.Pos.x + node.Size.x, node.TabBar->BarRect.Max.y);
    }

    /// <summary>
    /// What was drawn in a node's bar: its host window's draw list (where ImGui submits the tab bar and the chrome
    /// paints) and the foreground list (a dragged tab, the docking preview).
    /// </summary>
    [[nodiscard]] ink_count ink_in_bar(const ImGuiDockNode &node) {
        const ImRect bar = bar_of(node);
        ink_count count = {};
        if (node.HostWindow != nullptr && node.HostWindow->DrawList != nullptr) {
            count = ink_in(bar, *node.HostWindow->DrawList);
        }
        const ink_count foreground = ink_in(bar, *ImGui::GetForegroundDrawList(ImGui::GetMainViewport()));
        count.magenta += foreground.magenta;
        count.total += foreground.total;
        return count;
    }

    /// <summary>
    /// The vertices of the last frame in exactly this colour inside a rectangle, over every draw list.
    /// </summary>
    [[nodiscard]] usize vertices_of(const ImRect &rect, ImU32 colour) {
        usize count = 0;
        const ImDrawData *data = ImGui::GetDrawData();
        REQUIRE(data != nullptr);
        for (int index = 0; index < data->CmdListsCount; ++index) {
            for (const ImDrawVert &vertex : data->CmdLists[index]->VtxBuffer) {
                count += rect.Contains(vertex.pos) && vertex.col == colour ? 1u : 0u;
            }
        }
        return count;
    }

    /// <summary>
    /// The window's place among its node's tabs; -1 without a tab bar.
    /// </summary>
    [[nodiscard]] int tab_order(const ImGuiWindow &window) {
        if (window.DockNode == nullptr || window.DockNode->TabBar == nullptr) {
            return -1;
        }
        const ImGuiTabBar &tabs = *window.DockNode->TabBar;
        for (int index = 0; index < tabs.Tabs.Size; ++index) {
            if (tabs.Tabs[index].Window == &window) {
                return index;
            }
        }
        return -1;
    }

    [[nodiscard]] editor_test::headless_editor_options editor_options(bool project) {
        editor_test::headless_editor_options options = {};
        options.withProject = project;
        return options;
    }

    /// <summary>
    /// A workspace with the default panels and decorated_panel ("decorated", closed), the project's layout file, the
    /// test fonts baked (and with them the chrome font) at a UI scale, the canary on every stock widget colour and on
    /// ImGui's text, drawn as editor_layer draws it. Without a project it shows the start screen.
    /// </summary>
    class chrome_bench final {
        private:
            editor_test::headless_editor mEditor;
            imgui_frame_scope mScope;
            editor_test::ui_kit mKit;
            testing::temp_directory mDirectory = {};
            editor_workspace mWorkspace = {};

        public:
            explicit chrome_bench(f32 uiScale = 1.0f, bool fonts = true, bool project = true) :
                mEditor(editor_options(project)),
                mScope(DISPLAY) {
                const theme *midnight = find_builtin_theme("Midnight");
                REQUIRE(midnight != nullptr);
                mKit.kit().apply_theme(*midnight, uiScale);
                if (fonts) {
                    mKit.load_fonts(mDirectory.path() / "fonts");
                }
                mKit.kit().set_stock_style(kit::stock_style::CANARY);
                mWorkspace.set_layout_file(std::string(LAYOUT_FILE));
                mWorkspace.create_default_panels(mEditor.context());
                panel_descriptor descriptor = {};
                descriptor.name = std::string(DECORATED);
                descriptor.title = "Decorated";
                descriptor.openByDefault = false;
                descriptor.create = []() -> std::unique_ptr<editor_panel> {
                    return std::make_unique<decorated_panel>();
                };
                mWorkspace.panels().add(std::move(descriptor));
            }

            ~chrome_bench() = default;

            chrome_bench(const chrome_bench &) = delete;
            chrome_bench &operator=(const chrome_bench &) = delete;

        public:
            void frame() {
                ImGui::GetStyle().Colors[ImGuiCol_Text] = CANARY_TEXT;
                ImGui::GetStyle().Colors[ImGuiCol_TextDisabled] = CANARY_TEXT;
                mWorkspace.update(mEditor.context());
                mScope.begin_frame();
                {
                    const editor_test::kit_frame frame(mEditor.context());
                    mWorkspace.draw(mEditor.context());
                }
                mScope.end_frame();
            }

            void frames(int count) {
                for (int index = 0; index < count; ++index) {
                    frame();
                }
            }

            /// <summary>
            /// One frame with ImGui's log captured from its start to its end, as copy and the panel tests read text.
            /// </summary>
            [[nodiscard]] std::string logged_frame() {
                mWorkspace.update(mEditor.context());
                mScope.begin_frame();
                std::string logged = {};
                {
                    const editor_test::kit_frame frame(mEditor.context());
                    ImGui::Begin("##log");
                    ImGui::LogToBuffer();
                    // End() finishes a log begun in its window; detached from it, the log runs on through the frame.
                    ImGui::GetCurrentContext()->LogWindow = nullptr;
                    ImGui::End();
                    mWorkspace.draw(mEditor.context());
                    logged = ImGui::GetCurrentContext()->LogBuffer.c_str();
                    ImGui::LogFinish();
                }
                mScope.end_frame();
                return logged;
            }

            void mouse(const ImVec2 &position, bool down) {
                mScope.set_mouse(math::vec2(position.x, position.y), down);
                frame();
            }

            /// <summary>
            /// The pointer to a point (a frame), then the right button down (a frame) and up (a frame) there.
            /// </summary>
            void right_click(const ImVec2 &position) {
                mouse(position, false);
                ImGuiIO &io = ImGui::GetIO();
                io.AddMouseButtonEvent(ImGuiMouseButton_Right, true);
                frame();
                io.AddMouseButtonEvent(ImGuiMouseButton_Right, false);
                frame();
            }

            /// <summary>
            /// A key pressed (a frame) and let go (a frame).
            /// </summary>
            void key(ImGuiKey which) {
                ImGuiIO &io = ImGui::GetIO();
                io.AddKeyEvent(which, true);
                frame();
                io.AddKeyEvent(which, false);
                frame();
            }

            /// <summary>
            /// Clicks the item of the last frame's record keyed 'key' with the left button: the pointer to its centre
            /// (a frame), the button down (a frame) and up (a frame).
            /// </summary>
            void click_item(std::string_view key) {
                const kit::record_item *item = mKit.kit().record().find(key);
                REQUIRE(item != nullptr);
                const math::vec2 centre = item->bounds.centre();
                const ImVec2 at(centre.x, centre.y);
                mouse(at, false);
                mouse(at, true);
                mouse(at, false);
            }

            [[nodiscard]] editor_test::headless_editor &editor() noexcept {
                return mEditor;
            }

            [[nodiscard]] editor_workspace &workspace() noexcept {
                return mWorkspace;
            }

            [[nodiscard]] kit::kit_context &kit() noexcept {
                return mKit.kit();
            }

            [[nodiscard]] std::filesystem::path layout_file() const {
                return mEditor.project_directory() / ".conjure" / "editor_layout.ini";
            }

            [[nodiscard]] editor_panel &panel(std::string_view name) {
                editor_panel *found = mWorkspace.find_panel(name);
                REQUIRE(found != nullptr);
                return *found;
            }

            [[nodiscard]] decorated_panel &decorated() {
                if (mWorkspace.find_panel(DECORATED) == nullptr) {
                    REQUIRE(mWorkspace.open_panel(DECORATED));
                }
                decorated_panel *found = dynamic_cast<decorated_panel *>(&panel(DECORATED));
                REQUIRE(found != nullptr);
                return *found;
            }

            /// <summary>
            /// The ImGui window of the panel registered as 'name', found by its identity.
            /// </summary>
            [[nodiscard]] ImGuiWindow &window(std::string_view name) {
                const std::string id = editor_panel::window_name_for("", name);
                ImGuiWindow *found = ImGui::FindWindowByName(id.c_str());
                REQUIRE(found != nullptr);
                return *found;
            }

            /// <summary>
            /// Docks the panel registered as 'name' into the node 'node' as its last tab (outside a frame).
            /// </summary>
            void dock(std::string_view name, ImGuiID node) {
                const std::string id = editor_panel::window_name_for("", name);
                ImGui::DockBuilderDockWindow(id.c_str(), node);
            }

            /// <summary>
            /// The magenta vertices in the bar of every open panel: its node's bar, or its title bar while loose.
            /// </summary>
            [[nodiscard]] usize canary_ink_in_bars() {
                usize magenta = 0;
                for (const panel_descriptor &descriptor : mWorkspace.panels().descriptors()) {
                    const editor_panel *open = mWorkspace.find_panel(descriptor.name);
                    if (open == nullptr || !open->is_open()) {
                        continue;
                    }
                    const ImGuiWindow *found = ImGui::FindWindowByID(open->chrome().window_id());
                    if (found == nullptr || (!found->WasActive && !found->Active)) {
                        continue;
                    }
                    const bool docked = found->DockNode != nullptr && found->DockIsActive &&
                      found->DockNode->TabBar != nullptr;
                    const ink_count count = docked ? ink_in_bar(*found->DockNode)
                                                   : ink_in(found->TitleBarRect(), *found->DrawList);
                    if (count.magenta != 0) {
                        MESSAGE("magenta in the bar of ", descriptor.name, ": ", count.magenta);
                    }
                    magenta += count.magenta;
                }
                return magenta;
            }

            /// <summary>
            /// Drags with the left button from one point to another in steps, a frame per step, adding the canary ink
            /// of the bars at every step to 'inkSeen'; the button stays down.
            /// </summary>
            void drag(const ImVec2 &from, const ImVec2 &to, int steps, usize &inkSeen) {
                mouse(from, false);
                mouse(from, true);
                inkSeen += canary_ink_in_bars();
                for (int step = 1; step <= steps; ++step) {
                    const f32 t = static_cast<f32>(step) / static_cast<f32>(steps);
                    mouse(ImVec2(from.x + (to.x - from.x) * t, from.y + (to.y - from.y) * t), true);
                    inkSeen += canary_ink_in_bars();
                }
            }
    };

    /*-----------------------------------------------------------------------*/
    // The tab's context menu

    // The keys of the tab menu's items (editor_workspace.cpp), in their order, with their labels.
    constexpr std::string_view TAB_MENU_ITEMS[] = {"close", "close_others", "undock", "reset_layout"};
    constexpr std::string_view TAB_MENU_LABELS[] = {"Close", "Close others", "Undock", "Reset layout"};

    /// <summary>
    /// The window of the popup open; nullptr unless exactly one is open.
    /// </summary>
    [[nodiscard]] ImGuiWindow *open_popup_window() {
        const ImGuiContext &context = *ImGui::GetCurrentContext();
        if (context.OpenPopupStack.Size != 1) {
            return nullptr;
        }
        return context.OpenPopupStack[0].Window;
    }

    /// <summary>
    /// Where a right click opens the tab menu of a panel's window: its tab (in a node of one panel, the tab lies under
    /// the header), or its title bar while it is loose.
    /// </summary>
    [[nodiscard]] ImVec2 tab_point(const ImGuiWindow &window) {
        if (window.DockIsActive && window.DockNode != nullptr) {
            return window.DC.DockTabItemRect.GetCenter();
        }
        return window.TitleBarRect().GetCenter();
    }

    /// <summary>
    /// Opens the tab menu of the panel registered as 'name' with a right click at its tab, and draws the frame in which
    /// the menu shows (it sizes itself, hidden, in the one before). Returns the menu's popup window.
    /// </summary>
    ImGuiWindow &open_tab_menu(chrome_bench &bench, std::string_view name) {
        bench.right_click(tab_point(bench.window(name)));
        REQUIRE(bench.panel(name).chrome().tab_menu_requested());
        bench.frame();
        ImGuiWindow *popup = open_popup_window();
        REQUIRE(popup != nullptr);
        REQUIRE(popup->Active);
        return *popup;
    }

    /// <summary>
    /// The last frame's record item keyed 'key' of a kind (a Window menu item shares its key, the registry name, with
    /// the panel's tab); nullptr when there is none.
    /// </summary>
    [[nodiscard]] const kit::record_item *recorded_kind(
      chrome_bench &bench,
      std::string_view key,
      kit::widget_kind kind
    ) {
        for (const kit::record_item &item : bench.kit().record().items()) {
            if (item.kind == kind && bench.kit().record().key_of(item) == key) {
                return &item;
            }
        }
        return nullptr;
    }

    /// <summary>
    /// The last frame's first LABEL with this text (a tooltip's); nullptr when there is none.
    /// </summary>
    [[nodiscard]] const kit::record_item *label_with(chrome_bench &bench, std::string_view text) {
        for (const kit::record_item &item : bench.kit().record().items()) {
            if (item.kind == kit::widget_kind::LABEL && bench.kit().record().text_of(item) == text) {
                return &item;
            }
        }
        return nullptr;
    }

    /// <summary>
    /// The last frame's record item of a tab menu item.
    /// </summary>
    [[nodiscard]] const kit::record_item &tab_menu_item(chrome_bench &bench, std::string_view key) {
        const kit::record_item *item = bench.kit().record().find(key);
        REQUIRE(item != nullptr);
        return *item;
    }

    /// <summary>
    /// True when the last frame's tab menu item 'key' is drawn enabled.
    /// </summary>
    [[nodiscard]] bool tab_menu_enabled(chrome_bench &bench, std::string_view key) {
        return !tab_menu_item(bench, key).has(kit::item_state_flags::DISABLED);
    }

    /// <summary>
    /// The items ImGui registers inside popup windows, told apart by whether a kit widget registered them (the
    /// stock-item counter of 3.16.7, kept to popups: the workspace's unmigrated panels have stock items of their own).
    /// </summary>
    class popup_item_probe final : public kit::detail::item_probe {
        private:
            kit::detail::item_probe *mPrevious = nullptr;
            bool mHooksBefore = false;

        public:
            u32 kitItems = 0;
            u32 stockItems = 0;

        public:
            popup_item_probe() :
                mPrevious(kit::detail::install_item_probe(this)) {
                mHooksBefore = GImGui->TestEngineHookItems;
                GImGui->TestEngineHookItems = true;
            }

            ~popup_item_probe() override {
                (void) kit::detail::install_item_probe(mPrevious);
                GImGui->TestEngineHookItems = mHooksBefore;
            }

            popup_item_probe(const popup_item_probe &) = delete;
            popup_item_probe &operator=(const popup_item_probe &) = delete;

        public:
            void on_item(const kit::detail::item_event &event) override {
                const ImGuiWindow *window = event.context != nullptr ? event.context->CurrentWindow : nullptr;
                if (event.window || window == nullptr || (window->Flags & ImGuiWindowFlags_Popup) == 0) {
                    return;
                }
                if (!event.info && event.insideKit) {
                    ++kitItems;
                } else if (event.info && !event.insideKit) {
                    ++stockItems;
                }
            }

            void reset() noexcept {
                kitItems = 0;
                stockItems = 0;
            }
    };

    /// <summary>
    /// The items ImGui registers in the dock nodes' host windows, where the tab bars, the headers' actions and the
    /// docking preview live, told apart by whether the kit registered them (the stock-item counter of 3.16.7, kept to
    /// the dock chrome: the workspace's unmigrated panels have stock items of their own in their windows).
    /// </summary>
    class chrome_item_probe final : public kit::detail::item_probe {
        private:
            kit::detail::item_probe *mPrevious = nullptr;
            bool mHooksBefore = false;

        public:
            u32 kitItems = 0;
            u32 stockItems = 0;
            std::vector<std::string> stockLabels = {};

        public:
            chrome_item_probe() :
                mPrevious(kit::detail::install_item_probe(this)) {
                mHooksBefore = GImGui->TestEngineHookItems;
                GImGui->TestEngineHookItems = true;
            }

            ~chrome_item_probe() override {
                (void) kit::detail::install_item_probe(mPrevious);
                GImGui->TestEngineHookItems = mHooksBefore;
            }

            chrome_item_probe(const chrome_item_probe &) = delete;
            chrome_item_probe &operator=(const chrome_item_probe &) = delete;

        public:
            void on_item(const kit::detail::item_event &event) override {
                const ImGuiWindow *window = event.context != nullptr ? event.context->CurrentWindow : nullptr;
                if (event.window || window == nullptr || window->DockNodeAsHost == nullptr) {
                    return;
                }
                if (!event.info && event.insideKit) {
                    ++kitItems;
                } else if (event.info && !event.insideKit) {
                    ++stockItems;
                    stockLabels.emplace_back(event.label != nullptr ? event.label : "");
                }
            }
    };

    /// <summary>
    /// The default layout's bars at a UI scale: TAB_BAR tall, tabs of the measured width touching from the node's edge,
    /// no ImGui ink and the kit's labels in them, the Hierarchy's header, the Scene and Game icons.
    /// </summary>
    void check_default_layout_bars(f32 uiScale) {
        chrome_bench bench(uiScale);
        bench.frames(5);
        REQUIRE(bench.workspace().default_layouts_built() == 1);
        const kit::token_set &tokens = bench.kit().tokens();
        const f32 barHeight = tokens.px(kit::metric::TAB_BAR);
        CHECK(barHeight == doctest::Approx(std::round(28.0f * uiScale)));

        std::vector<const ImGuiDockNode *> nodes = {};
        for (const std::string_view name : DEFAULT_PANELS) {
            CAPTURE(name);
            const editor_panel &panel = bench.panel(name);
            const ImGuiWindow &window = bench.window(name);
            REQUIRE(window.DockNode != nullptr);
            REQUIRE(window.DockIsActive);
            const ImGuiDockNode &node = *window.DockNode;
            REQUIRE(node.TabBar != nullptr);
            CHECK_FALSE(node.IsFloatingNode());
            // The bar, the tab and the offset of the window's contents.
            CHECK(node.TabBar->BarRect.GetHeight() == doctest::Approx(barHeight));
            CHECK(window.DC.DockTabItemRect.GetHeight() == doctest::Approx(barHeight));
            CHECK(window.TitleBarHeight == doctest::Approx(barHeight));
            // The window name spells the width the kit measured, and the identity is the registry name.
            CHECK(panel.chrome().spacer_name());
            const kit::tab_decoration &decoration = panel.chrome().decoration();
            const f32 measured = kit::tab_width(panel.title(), decoration, bench.kit().metrics(), tokens);
            CHECK(panel.chrome().tab_width() == doctest::Approx(measured));
            // Exactly that wide where the bar holds every tab (a column too narrow shrinks them all).
            if (node.Windows.Size > 1 && node.TabBar->WidthAllTabsIdeal <= node.TabBar->BarRect.GetWidth()) {
                CHECK(window.DC.DockTabItemRect.GetWidth() == doctest::Approx(measured));
            }
            CHECK(window.ID == ImHashStr(editor_panel::window_name_for("", name).c_str()));
            CHECK(std::string_view(window.Name).find(panel.title()) == std::string_view::npos);
            if (std::find(nodes.begin(), nodes.end(), &node) == nodes.end()) {
                nodes.push_back(&node);
            }
        }
        CHECK(bench.panel("viewport").chrome().decoration().icon.empty());
        CHECK(bench.panel("game").chrome().decoration().icon.empty());

        for (const ImGuiDockNode *node : nodes) {
            CAPTURE(node->ID);
            const ink_count count = ink_in_bar(*node);
            CHECK(count.magenta == 0);
            CHECK(count.total > 0);
            // The shown panel's label is strong, under the bar runs the line.
            const ImRect bar = bar_of(*node);
            CHECK(vertices_of(bar, packed(tokens, kit::colour_token::STRONG)) > 0);
            const ImRect under(bar.Min.x, bar.Max.y, bar.Max.x, bar.Max.y + tokens.px(kit::metric::LINE_WIDTH));
            CHECK(vertices_of(ImRect(under.Min.x, under.Min.y - 0.5f, under.Max.x, under.Max.y + 0.5f),
              packed(tokens, kit::colour_token::LINE2)) > 0);
            // Tabs touch and start at the node's edge, each with its 1 px line2 divider at its right edge.
            const ImGuiTabBar &tabs = *node->TabBar;
            const f32 line = tokens.px(kit::metric::LINE_WIDTH);
            if (node->Windows.Size > 1) {
                for (const ImGuiTabItem &tab : tabs.Tabs) {
                    REQUIRE(tab.Window != nullptr);
                    const ImRect drawn = tab.Window->DC.DockTabItemRect;
                    const ImRect divider(drawn.Max.x - line - 0.5f, drawn.Min.y, drawn.Max.x + 0.5f, drawn.Max.y);
                    CHECK(vertices_of(divider, packed(tokens, kit::colour_token::LINE2)) > 0);
                }
                CHECK(tabs.Tabs[0].Offset == doctest::Approx(0.0f));
                CHECK(tabs.BarRect.Min.x == doctest::Approx(node->Pos.x));
                for (int index = 1; index < tabs.Tabs.Size; ++index) {
                    const ImGuiTabItem &before = tabs.Tabs[index - 1];
                    CHECK(tabs.Tabs[index].Offset == doctest::Approx(before.Offset + before.Width));
                }
            }
        }

        // The Hierarchy is alone in its column: a header in head with its title in HEADING strong, no overline.
        const ImGuiDockNode &column = *bench.window("hierarchy").DockNode;
        REQUIRE(column.Windows.Size == 1);
        const ImRect header = bar_of(column);
        CHECK(vertices_of(header, packed(tokens, kit::colour_token::HEAD)) > 0);
        CHECK(vertices_of(header, packed(tokens, kit::colour_token::ACCENT)) == 0);
        const kit::record_item *headerItem = bench.kit().record().find("hierarchy");
        REQUIRE(headerItem != nullptr);
        CHECK(headerItem->kind == kit::widget_kind::CONTAINER);
        CHECK(headerItem->role == kit::type_role::HEADING);
        CHECK(headerItem->fill == kit::colour_token::HEAD);
        CHECK(bench.kit().record().text_of(*headerItem) == "Hierarchy");

        // The Scene tab is selected: its 2 px accent overline, its icon in strong before its label.
        const ImRect scene = bench.window("viewport").DC.DockTabItemRect;
        const f32 overline = tokens.px(kit::metric::OVERLINE);
        CHECK(vertices_of(ImRect(scene.Min.x, scene.Min.y, scene.Max.x, scene.Min.y + overline),
          packed(tokens, kit::colour_token::ACCENT)) > 0);
        const f32 iconLeft = scene.Min.x + tokens.px(kit::metric::PAD_TAB);
        const ImRect icon(iconLeft, scene.Min.y, iconLeft + tokens.px(kit::metric::ICON_SMALL), scene.Max.y);
        CHECK(vertices_of(icon, packed(tokens, kit::colour_token::STRONG)) > 0);
        const kit::record_item *sceneItem = bench.kit().record().find("viewport");
        REQUIRE(sceneItem != nullptr);
        CHECK(sceneItem->fill == kit::colour_token::PANEL);
        CHECK(bench.kit().record().text_of(*sceneItem) == "Scene");
        const kit::record_item *gameItem = bench.kit().record().find("game");
        REQUIRE(gameItem != nullptr);
        CHECK(gameItem->text == kit::colour_token::MUTED);
        CHECK(bench.canary_ink_in_bars() == 0);
    }
}

TEST_SUITE("editor/ui/editor_panel") {

    TEST_CASE("editor_panel - draws its contents only while open and inside a frame") {
        editor_test::headless_editor editor = {};
        int draws = 0;
        int updates = 0;
        counting_panel panel(&draws, &updates);
        CHECK(panel.title() == "Counting");
        CHECK(panel.is_open());
        panel.draw(editor.context());
        CHECK(draws == 0);
        imgui_frame_scope scope{};
        scope.begin_frame();
        panel.draw(editor.context());
        scope.end_frame();
        CHECK(draws == 1);
        panel.set_open(false);
        scope.begin_frame();
        panel.draw(editor.context());
        scope.end_frame();
        CHECK(draws == 1);
        panel.update(editor.context());
        CHECK(updates == 1);
    }

    TEST_CASE("editor_panel - the window is the title until the panel gets its registry name") {
        editor_test::headless_editor editor = {};
        int draws = 0;
        int updates = 0;
        counting_panel panel(&draws, &updates);
        CHECK(panel.registry_name().empty());
        CHECK(panel.window_name() == "Counting");
        panel.set_registry_name("counter");
        CHECK(panel.registry_name() == "counter");
        CHECK(panel.window_name() == "Counting###counter");
        CHECK(panel.title() == "Counting");
        imgui_frame_scope scope{};
        scope.begin_frame();
        panel.draw(editor.context());
        scope.end_frame();
        // ImGui knows the window by the part from "###" on: the identity is the registry name, not the title.
        const ImGuiWindow *window = ImGui::FindWindowByName("###counter");
        REQUIRE(window != nullptr);
        CHECK(window == ImGui::FindWindowByName("Another title###counter"));
        CHECK(ImGui::FindWindowByName("Counting") == nullptr);
        panel.set_registry_name("");
        CHECK(panel.window_name() == "Counting");
    }

    TEST_CASE("editor_panel - window_name_for joins the title and the registry name") {
        CHECK(editor_panel::window_name_for("Scene", "viewport") == "Scene###viewport");
        CHECK(editor_panel::window_name_for("Tool", "plugin.Tool") == "Tool###plugin.Tool");
        CHECK(editor_panel::window_name_for("Scene", "") == "Scene");
        CHECK(editor_panel::window_name_for("", "viewport") == "###viewport");
    }

    TEST_CASE("panel_registry - remove takes one descriptor by name") {
        panel_registry registry = {};
        panel_descriptor descriptor = {};
        descriptor.create = []() -> std::unique_ptr<editor_panel> {
            return nullptr;
        };
        descriptor.name = "a";
        registry.add(descriptor);
        descriptor.name = "b";
        registry.add(descriptor);
        CHECK(registry.remove("a"));
        CHECK_FALSE(registry.remove("a"));
        CHECK_FALSE(registry.remove(""));
        CHECK(registry.size() == 1);
        CHECK(registry.find("b") != nullptr);
    }

    TEST_CASE("panel_registry - adds, replaces, finds and removes descriptors by owner") {
        panel_registry registry = {};
        panel_descriptor descriptor = {};
        descriptor.name = "a";
        descriptor.title = "A";
        descriptor.create = []() -> std::unique_ptr<editor_panel> {
            return nullptr;
        };
        registry.add(descriptor);
        descriptor.name = "b";
        descriptor.owner = "plugin";
        registry.add(descriptor);
        CHECK(registry.size() == 2);
        REQUIRE(registry.find("a") != nullptr);
        CHECK(registry.find("a")->title == "A");
        descriptor.name = "a";
        descriptor.owner = "editor";
        descriptor.title = "Renamed";
        registry.add(descriptor);
        CHECK(registry.size() == 2);
        CHECK(registry.find("a")->title == "Renamed");
        panel_descriptor invalid = {};
        registry.add(invalid);
        CHECK(registry.size() == 2);
        CHECK(registry.remove_owned_by("plugin") == 1);
        CHECK(registry.find("b") == nullptr);
        CHECK(registry.remove_owned_by("plugin") == 0);
        CHECK(registry.descriptors().size() == 1);
    }

    TEST_CASE("panel_registry - a legacy module panel wraps the C draw callback under '<module>.<title>'") {
        editor_test::headless_editor editor = {};
        panel_registry registry = {};
        int draws = 0;
        module_panel_entry entry = legacy_entry("Tool", &draws);
        entry.legacy.openByDefault = false;
        registry.add_module_panel(entry);
        // An entry that cannot draw is left out: no callback, no title, no name.
        module_panel_entry broken = legacy_entry("Broken", &draws);
        broken.legacy.draw = nullptr;
        registry.add_module_panel(broken);
        module_panel_entry untitled = legacy_entry("Untitled", &draws);
        untitled.title.clear();
        registry.add_module_panel(untitled);
        module_panel_entry unnamed = legacy_entry("Unnamed", &draws);
        unnamed.name.clear();
        registry.add_module_panel(unnamed);
        REQUIRE(registry.size() == 1);
        const panel_descriptor *found = registry.find("plugin.Tool");
        REQUIRE(found != nullptr);
        CHECK(found->owner == "plugin");
        CHECK(found->title == "Tool");
        CHECK_FALSE(found->openByDefault);
        std::unique_ptr<editor_panel> panel = found->create();
        REQUIRE(panel != nullptr);
        CHECK(panel->title() == "Tool");
        CHECK(panel->icon().empty());
        imgui_frame_scope scope{};
        scope.begin_frame();
        panel->set_open(true);
        panel->draw(editor.context());
        scope.end_frame();
        CHECK(draws == 1);
        // Closed, or outside a frame, the module's callback is not called.
        panel->set_open(false);
        scope.begin_frame();
        panel->draw(editor.context());
        scope.end_frame();
        panel->set_open(true);
        panel->draw(editor.context());
        CHECK(draws == 1);
    }

    TEST_CASE("panel_registry - a kit module panel draws through its begun shell as '<module>.<name>', its icon on") {
        editor_test::headless_editor editor = {};
        panel_registry registry = {};
        kit_draw_log log = {};
        module_panel_entry entry = kit_entry("tool", &log);
        entry.kit.openByDefault = false;
        registry.add_module_panel(entry);
        module_panel_entry broken = kit_entry("broken", &log);
        broken.kit.draw = nullptr;
        registry.add_module_panel(broken);
        REQUIRE(registry.size() == 1);
        const panel_descriptor *found = registry.find("plugin.tool");
        REQUIRE(found != nullptr);
        CHECK(found->title == "Kit tool");
        CHECK(found->owner == "plugin");
        CHECK_FALSE(found->openByDefault);
        std::unique_ptr<editor_panel> panel = found->create();
        REQUIRE(panel != nullptr);
        CHECK(panel->title() == "Kit tool");
        CHECK(panel->icon() == "play.play");

        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        panel->set_registry_name("plugin.tool");
        panel->set_open(true);
        draw_panel_frame(editor, scope, *panel);
        CHECK(log.draws == 1);
        CHECK(log.shell != nullptr);
        CHECK(log.visible);
        CHECK(panel->chrome().decoration().icon == "play.play");
        // Not a panel of a loaded module: there is no consumer entry to note its stock items in, and nothing breaks.
        CHECK(editor.context().module_consumer().panels().empty());
    }

    TEST_CASE("editor_panel - a module's kit panel draws with the kit in the canary, a stock item it adds is counted "
      "[kit_conformance]") {
        editor_test::headless_editor editor = {};
        modules::module_manager &manager = *editor.context().modules();
        CONJURE_REQUIRE_OK(manager.load(editor_test::add_ui_plugin(editor)));
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        panel_registry registry = {};
        std::unique_ptr<editor_panel> panel = make_plugin_panel(editor, registry, editor_test::UI_PLUGIN_KIT_PANEL);
        CHECK(panel->icon() == editor_test::UI_PLUGIN_ICON);

        draw_panel_frame(editor, scope, *panel);
        const editor_test::ui_plugin_probe &probe = editor_test::ui_plugin();
        CHECK(probe.kitDraws == 1);
        CHECK(probe.kitShell != nullptr);
        CHECK(probe.kitShellVisible);
        // Its button is a kit widget, in the frame record; it drew nothing stock, so nothing magenta, and 0 is noted.
        CHECK(uiKit.kit().record().find(editor_test::UI_PLUGIN_KIT_BUTTON) != nullptr);
        CHECK(magenta_vertices(panel_window(*panel)) == 0);
        CHECK(noted_stock_items(editor, editor_test::UI_PLUGIN_KIT_PANEL) == 0);

        // A module that calls ImGui itself (it shares the engine's one context) bypasses the kit: its stock widgets
        // show the canary, and the counter reports them for the module.
        editor_test::ui_plugin().kitStockButtons = 2;
        draw_panel_frame(editor, scope, *panel);
        CHECK(magenta_vertices(panel_window(*panel)) > 0);
        CHECK(noted_stock_items(editor, editor_test::UI_PLUGIN_KIT_PANEL) == 2);
        const core::json::document list = editor.ok("module.list");
        bool listed = false;
        for (const core::json::value module : list.root()["modules"]) {
            for (const core::json::value entry : module["panels"]) {
                if (entry["name"].as_string() == editor_test::UI_PLUGIN_KIT_PANEL) {
                    listed = true;
                    CHECK(entry["record"].as_string() == "kit");
                    CHECK(entry["stockItems"].as_u64() == 2);
                }
            }
        }
        CHECK(listed);
        // A frame without them notes 0 again: the count is the last drawn frame's.
        editor_test::ui_plugin().kitStockButtons = 0;
        draw_panel_frame(editor, scope, *panel);
        CHECK(noted_stock_items(editor, editor_test::UI_PLUGIN_KIT_PANEL) == 0);
    }

    TEST_CASE("editor_panel - a legacy module panel draws in COMPAT: the ImGui context, the kit's look, no canary "
      "[kit_conformance]") {
        editor_test::headless_editor editor = {};
        modules::module_manager &manager = *editor.context().modules();
        CONJURE_REQUIRE_OK(manager.load(editor_test::add_ui_plugin(editor)));
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        // The global style is the canary (3.16.7, the test kit's as a Debug editor's): stock widgets anywhere else show
        // it.
        REQUIRE(uiKit.kit().stock() == kit::stock_style::CANARY);
        panel_registry registry = {};
        std::unique_ptr<editor_panel> panel = make_plugin_panel(editor, registry, editor_test::UI_PLUGIN_LEGACY_PANEL);
        editor_test::ui_plugin().legacyStockButtons = 3;
        // A new window's first frame lays it out hidden; the second shows it.
        draw_panel_frame(editor, scope, *panel);

        scope.begin_frame();
        {
            const editor_test::kit_frame frame(editor.context());
            // Even inside a surface that pushed the canary, the COMPAT panel's stock widgets take the COMPAT look.
            const kit::stock_canary_scope canary;
            REQUIRE(canary.pushed() > 0);
            ImGui::SetNextWindowPos(MODULE_PANEL_POS);
            ImGui::SetNextWindowSize(MODULE_PANEL_SIZE);
            panel->draw(editor.context());
        }
        scope.end_frame();

        const editor_test::ui_plugin_probe &probe = editor_test::ui_plugin();
        CHECK(probe.legacyDraws == 2);
        CHECK(probe.legacyContext != nullptr);
        CHECK(probe.legacyContext == probe.currentContextInLegacyDraw);
        CHECK(probe.legacyContext == static_cast<void *>(scope.context()));
        const ImGuiWindow &window = panel_window(*panel);
        CHECK(magenta_vertices(window) == 0);
        CHECK(kit_test::count_vertices(*window.DrawList, compat_colour(uiKit.kit(), "Button")) > 0);
        CHECK(noted_stock_items(editor, editor_test::UI_PLUGIN_LEGACY_PANEL) == 3);

        // The same stock button drawn outside a COMPAT panel shows the canary: the panel's scope is what contains it.
        for (int frameIndex = 0; frameIndex < 2; ++frameIndex) {
            scope.begin_frame();
            {
                const editor_test::kit_frame frame(editor.context());
                ImGui::SetNextWindowPos(MODULE_PANEL_POS);
                ImGui::SetNextWindowSize(MODULE_PANEL_SIZE);
                ImGui::Begin("Outside COMPAT");
                (void) ImGui::Button(editor_test::UI_PLUGIN_STOCK_BUTTON.data());
                ImGui::End();
            }
            scope.end_frame();
        }
        const ImGuiWindow *outside = ImGui::FindWindowByName("Outside COMPAT");
        REQUIRE(outside != nullptr);
        CHECK(magenta_vertices(*outside) > 0);
        CHECK(editor.log().contains(core::log_level::WARN, "'Outside COMPAT'"));
    }

    TEST_CASE("editor_panel - the stock-item counter of a module's draw forwards every item and restores the hooks") {
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        // A new window's first frame lays it out hidden; the second shows it.
        scope.begin_frame();
        ImGui::SetNextWindowPos(MODULE_PANEL_POS);
        ImGui::SetNextWindowSize(MODULE_PANEL_SIZE);
        ImGui::Begin("Counter");
        ImGui::End();
        scope.end_frame();
        scope.begin_frame();
        ImGui::SetNextWindowPos(MODULE_PANEL_POS);
        ImGui::SetNextWindowSize(MODULE_PANEL_SIZE);
        ImGui::Begin("Counter");
        ImGuiContext &context = *ImGui::GetCurrentContext();
        {
            // Under a test's probe: the module's stock items reach it too, and its hooks stay on afterwards.
            kit_test::kit_probe_scope outer;
            {
                module_draw_scope counter;
                CHECK(kit::detail::installed_item_probe() == &counter);
                CHECK(context.TestEngineHookItems);
                (void) ImGui::Button("One");
                (void) ImGui::Button("Two");
                kit::button_props props = {};
                props.label = "Kit";
                (void) kit::button("kit_button", props);
                CHECK(counter.stock_items() == 2);
            }
            CHECK(outer.stock_items() == 2);
            CHECK(outer.kit_items() >= 1);
            CHECK(kit::detail::installed_item_probe() == &outer);
            CHECK(context.TestEngineHookItems);
        }
        // Alone: it turns the hooks on for its life and off again after.
        CHECK(kit::detail::installed_item_probe() == nullptr);
        CHECK_FALSE(context.TestEngineHookItems);
        {
            module_draw_scope counter;
            CHECK(context.TestEngineHookItems);
            (void) ImGui::Button("Three");
            CHECK(counter.stock_items() == 1);
        }
        CHECK_FALSE(context.TestEngineHookItems);
        CHECK(kit::detail::installed_item_probe() == nullptr);
        ImGui::End();
        scope.end_frame();
    }

    TEST_CASE("editor_panel - the COMPAT scope pushes each stock widget colour in its COMPAT look, none without kit") {
        imgui_frame_scope scope{};
        usize stockWidgets = 0;
        for (const kit::stock_colour &entry : kit::stock_colours()) {
            stockWidgets += entry.group == kit::stock_group::STOCK_WIDGET ? 1 : 0;
        }
        REQUIRE(stockWidgets > 0);
        scope.begin_frame();
        {
            const compat_style_scope none;
            CHECK(none.pushed() == 0);
        }
        {
            editor_test::ui_kit uiKit;
            uiKit.kit().set_stock_style(kit::stock_style::CANARY);
            const ImGuiStyle &style = ImGui::GetStyle();
            const ImVec4 before = style.Colors[ImGuiCol_Button];
            {
                const compat_style_scope compat;
                CHECK(compat.pushed() == stockWidgets);
                const theme_colour expected = compat_colour(uiKit.kit(), "Button");
                const ImVec4 now = style.Colors[ImGuiCol_Button];
                CHECK(now.x == doctest::Approx(static_cast<f32>(expected.r) / 255.0f));
                CHECK(now.y == doctest::Approx(static_cast<f32>(expected.g) / 255.0f));
                CHECK(now.z == doctest::Approx(static_cast<f32>(expected.b) / 255.0f));
                CHECK(now.w == doctest::Approx(static_cast<f32>(expected.a) / 255.0f));
            }
            // Popped as it ends: the global canary is back.
            CHECK(style.Colors[ImGuiCol_Button].x == before.x);
            CHECK(style.Colors[ImGuiCol_Button].w == before.w);
            CHECK(ImGui::GetCurrentContext()->ColorStack.Size == 0);
        }
        scope.end_frame();
        CHECK(current_imgui_context() == static_cast<void *>(scope.context()));
    }

    TEST_CASE("editor_panel - a panel publishes its icon and decoration each frame and begins without a close button") {
        editor_test::headless_editor editor = {};
        imgui_frame_scope scope{};
        decorated_panel panel = {};
        panel.set_icon("play.play");
        panel.set_badge("3", kit::tone::PLAY);
        panel.set_dot(true);
        panel.set_unsaved(true);
        scope.begin_frame();
        panel.draw(editor.context());
        scope.end_frame();
        CHECK(panel.draws() == 1);
        const kit::tab_decoration &decoration = panel.chrome().decoration();
        CHECK(decoration.icon == "play.play");
        CHECK(decoration.badge == "3");
        CHECK(decoration.badgeTone == kit::tone::PLAY);
        CHECK(decoration.statusDot);
        CHECK(decoration.unsaved);
        // A frame that publishes less shows less.
        panel.set_badge("");
        panel.set_dot(false);
        panel.set_unsaved(false);
        scope.begin_frame();
        panel.draw(editor.context());
        scope.end_frame();
        CHECK(panel.chrome().decoration().badge.empty());
        CHECK_FALSE(panel.chrome().decoration().statusDot);
        CHECK_FALSE(panel.chrome().decoration().unsaved);
        // Without a registry name, a kit context or the chrome font there is no dock chrome: the plain window, which
        // still has neither a close button nor a collapse button.
        const ImGuiWindow *window = ImGui::FindWindowByName("Decorated");
        REQUIRE(window != nullptr);
        CHECK_FALSE(window->HasCloseButton);
        CHECK((window->Flags & ImGuiWindowFlags_NoCollapse) != 0);
        CHECK_FALSE(panel.chrome().spacer_name());
        CHECK(panel.chrome().window_id() == window->ID);
    }

    TEST_CASE("editor_panel - every tab bar of the default layout is 28 px with no ImGui ink at 100 %") {
        check_default_layout_bars(1.0f);
    }

    TEST_CASE("editor_panel - every tab bar of the default layout is 42 px with no ImGui ink at 150 %") {
        check_default_layout_bars(1.5f);
    }

    TEST_CASE("editor_panel - a narrow column shrinks its tabs and ImGui still draws no ink, ellipsis or tooltip") {
        chrome_bench bench{};
        bench.frames(4);
        REQUIRE(bench.workspace().open_panel("asset_properties"));
        bench.frames(2);
        const ImGuiWindow &inspector = bench.window("inspector");
        REQUIRE(inspector.DockNode != nullptr);
        const ImGuiID column = inspector.DockNode->ID;
        ImGui::DockBuilderSetNodeSize(column, ImVec2(110.0f, inspector.DockNode->Size.y));
        bench.frames(3);
        const ImGuiDockNode *node = ImGui::DockBuilderGetNode(column);
        REQUIRE(node != nullptr);
        REQUIRE(node->TabBar != nullptr);
        CHECK(node->Size.x < 140.0f);
        CHECK(node->TabBar->WidthAllTabsIdeal > node->TabBar->BarRect.GetWidth());
        bool shrunk = false;
        for (const ImGuiTabItem &tab : node->TabBar->Tabs) {
            shrunk = shrunk || tab.Width + 0.5f < tab.ContentWidth;
        }
        CHECK(shrunk);
        CHECK(ink_in_bar(*node).magenta == 0);
        CHECK(bench.canary_ink_in_bars() == 0);
        // The kit's label gives way to the shrunk tab with its own ellipsis: nothing of it leaves the tab.
        const ImRect properties = bench.window("asset_properties").DC.DockTabItemRect;
        const kit::token_set &tokens = bench.kit().tokens();
        const ImRect beyond(properties.Max.x, properties.Min.y, properties.Max.x + 200.0f, properties.Max.y);
        CHECK(vertices_of(beyond, packed(tokens, kit::colour_token::MUTED)) == 0);
        // Resting on a clipped tab shows no tooltip (it would be an empty box: the label is spacers).
        for (int frame = 0; frame < 90; ++frame) {
            bench.mouse(properties.GetCenter(), false);
        }
        const ImGuiWindow *tooltip = ImGui::FindWindowByName("##Tooltip_00");
        CHECK((tooltip == nullptr || !tooltip->Active));
    }

    TEST_CASE("editor_panel - a saved layout restores by its ### identity, whatever the next session's spacers") {
        std::string saved = {};
        std::vector<std::pair<std::string_view, ImGuiID>> docks = {};
        std::vector<std::pair<std::string_view, int>> orders = {};
        {
            chrome_bench bench{};
            bench.frames(4);
            REQUIRE(bench.workspace().default_layouts_built() == 1);
            for (const std::string_view name : DEFAULT_PANELS) {
                const ImGuiWindow &window = bench.window(name);
                docks.emplace_back(name, window.DockId);
                orders.emplace_back(name, tab_order(window));
            }
            REQUIRE(std::filesystem::is_regular_file(bench.layout_file()));
            saved = editor_test::read_text_file(bench.layout_file());
        }
        // The file names windows by their ### part alone: no spacer reaches it.
        CHECK(saved.find("\xEE\x80") == std::string::npos);
        CHECK(saved.find("[Window][###viewport]") != std::string::npos);

        chrome_bench next{};
        // Another decoration: other spacers, other window names.
        next.decorated().set_badge("12");
        std::filesystem::create_directories(next.layout_file().parent_path());
        {
            std::ofstream out(next.layout_file(), std::ios::binary | std::ios::trunc);
            out << saved;
        }
        next.frames(4);
        CHECK(next.workspace().default_layouts_built() == 0);
        for (usize index = 0; index < docks.size(); ++index) {
            CAPTURE(docks[index].first);
            const ImGuiWindow &window = next.window(docks[index].first);
            CHECK(window.DockId == docks[index].second);
            CHECK(tab_order(window) == orders[index].second);
        }
        CHECK(next.canary_ink_in_bars() == 0);
    }

    TEST_CASE("editor_panel - badge changes rename a window without dirtying the layout file") {
        chrome_bench bench{};
        bench.frames(2);
        bench.dock(DECORATED, bench.window("persist").DockNode->ID);
        decorated_panel &panel = bench.decorated();
        // The default layout is written in its first frame, before the bars take their strips; the settled layout is
        // written io.IniSavingRate (5 s) later. Settle first.
        bench.frames(400);
        REQUIRE(std::filesystem::is_regular_file(bench.layout_file()));
        REQUIRE(GImGui->SettingsDirtyTimer <= 0.0f);
        const std::string before = editor_test::read_text_file(bench.layout_file());
        std::string lastName(panel.window_name());
        usize renames = 0;
        // 400 frames of 1/60 s: well past io.IniSavingRate.
        for (int frame = 0; frame < 400; ++frame) {
            panel.set_badge(std::to_string((frame / 7) % 120));
            bench.frame();
            CHECK(GImGui->SettingsDirtyTimer <= 0.0f);
            const std::string name(panel.window_name());
            renames += name != lastName ? 1u : 0u;
            lastName = name;
        }
        CHECK(renames >= 2);
        CHECK(editor_test::read_text_file(bench.layout_file()) == before);
        CHECK(bench.canary_ink_in_bars() == 0);
    }

    TEST_CASE("editor_panel - dragging a tab along its bar reorders it") {
        chrome_bench bench{};
        bench.frames(4);
        const ImGuiWindow &assets = bench.window("assets");
        const ImGuiWindow &persist = bench.window("persist");
        REQUIRE(assets.DockNode == persist.DockNode);
        const ImGuiDockNode *node = assets.DockNode;
        REQUIRE(node->TabBar->Tabs[0].Window == &assets);
        const ImRect from = assets.DC.DockTabItemRect;
        const ImRect past = persist.DC.DockTabItemRect;
        usize ink = 0;
        bench.drag(from.GetCenter(), ImVec2(past.Max.x + 12.0f, from.GetCenter().y), 12, ink);
        bench.mouse(ImVec2(past.Max.x + 12.0f, from.GetCenter().y), false);
        bench.frames(2);
        CHECK(ink == 0);
        REQUIRE(assets.DockNode == node);
        CHECK(node->TabBar->Tabs[0].Window == &persist);
        CHECK(node->TabBar->Tabs[1].Window == &assets);
        CHECK(bench.canary_ink_in_bars() == 0);
    }

    TEST_CASE("editor_panel - a tab dragged out floats in a node of its own, laid out in the chrome at NewFrame") {
        chrome_bench bench{};
        bench.frames(4);
        // The chrome font is ImGui's default font while NewFrame runs (and lays out the floating nodes): a NewFramePre
        // hook added after the workspace's sees it.
        bool chromeWasDefault = false;
        ImGuiContextHook probe = {};
        probe.Type = ImGuiContextHookType_NewFramePre;
        probe.UserData = &chromeWasDefault;
        probe.Callback = [](ImGuiContext *context, ImGuiContextHook *hook) {
            bool &seen = *static_cast<bool *>(hook->UserData);
            const ImFont *chrome = kit::find_chrome_font(*context->IO.Fonts);
            seen = seen || (chrome != nullptr && context->IO.FontDefault == chrome);
        };
        const ImGuiID probeId = ImGui::AddContextHook(ImGui::GetCurrentContext(), &probe);

        const ImGuiWindow &console = bench.window("console");
        const ImRect tab = console.DC.DockTabItemRect;
        usize ink = 0;
        const ImVec2 to(tab.GetCenter().x - 300.0f, tab.GetCenter().y - 260.0f);
        bench.drag(tab.GetCenter(), to, 16, ink);
        bench.mouse(to, false);
        ink += bench.canary_ink_in_bars();
        for (int frame = 0; frame < 4; ++frame) {
            bench.frame();
            ink += bench.canary_ink_in_bars();
        }
        ImGui::RemoveContextHook(ImGui::GetCurrentContext(), probeId);
        CHECK(chromeWasDefault);
        // The rest of the frame starts on the UI font again.
        CHECK(ImGui::GetFont() == ImGui::GetIO().Fonts->Fonts[0]);
        CHECK(ink == 0);
        REQUIRE(console.DockNode != nullptr);
        const ImGuiDockNode &node = *console.DockNode;
        CHECK(node.IsFloatingNode());
        CHECK(console.DockIsActive);
        REQUIRE(node.TabBar != nullptr);
        const kit::token_set &tokens = bench.kit().tokens();
        const f32 barHeight = tokens.px(kit::metric::TAB_BAR);
        CHECK(node.TabBar->BarRect.GetHeight() == doctest::Approx(barHeight));
        CHECK(console.TitleBarHeight == doctest::Approx(barHeight));
        // Laid out in the chrome font at NewFrame: the tab has the spelt width (the UI font has no spacers and would
        // give each one its fallback's width).
        CHECK(console.DC.DockTabItemRect.GetWidth() == doctest::Approx(bench.panel("console").chrome().tab_width()));
        // Alone in its node: the header.
        CHECK(vertices_of(bar_of(node), packed(tokens, kit::colour_token::HEAD)) > 0);
    }

    TEST_CASE("editor_panel - a panel opening afloat spends its first frame loose under the kit's header") {
        chrome_bench bench{};
        bench.frames(3);
        (void) bench.decorated();
        bench.frame();
        // The decorated panel has no place in the layout: its first frame is loose, with the title bar ImGui fills in
        // the bar colour and labels with spacers, and the kit's header over it.
        const ImGuiWindow &window = bench.window(DECORATED);
        REQUIRE_FALSE(window.DockIsActive);
        REQUIRE((window.Flags & ImGuiWindowFlags_NoTitleBar) == 0);
        const kit::token_set &tokens = bench.kit().tokens();
        const ImRect title = window.TitleBarRect();
        CHECK(title.GetHeight() == doctest::Approx(tokens.px(kit::metric::TAB_BAR)));
        CHECK(ink_in(title, *window.DrawList).magenta == 0);
        // ImGui hides a window's first frame while it sizes itself, so its draw list is looked at, not the frame's.
        const ImU32 head = packed(tokens, kit::colour_token::HEAD);
        usize headVertices = 0;
        for (const ImDrawVert &vertex : window.DrawList->VtxBuffer) {
            headVertices += title.Contains(vertex.pos) && vertex.col == head ? 1u : 0u;
        }
        CHECK(headVertices > 0);
        // From the next frame on it lives in a floating node of its own, its header in the bar.
        bench.frames(2);
        REQUIRE(window.DockNode != nullptr);
        CHECK(window.DockIsActive);
        CHECK(window.DockNode->IsFloatingNode());
        CHECK(window.DockNode->TabBar->BarRect.GetHeight() == doctest::Approx(tokens.px(kit::metric::TAB_BAR)));
        CHECK(vertices_of(bar_of(*window.DockNode), packed(tokens, kit::colour_token::HEAD)) > 0);
        CHECK(bench.canary_ink_in_bars() == 0);
    }

    TEST_CASE("editor_panel - a floating panel dragged over a node shows the docking preview and docks as a tab") {
        chrome_bench bench{};
        bench.frames(4);
        const ImGuiWindow &console = bench.window("console");
        const ImRect tab = console.DC.DockTabItemRect;
        usize ink = 0;
        const ImVec2 out(tab.GetCenter().x - 300.0f, tab.GetCenter().y - 260.0f);
        bench.drag(tab.GetCenter(), out, 16, ink);
        bench.mouse(out, false);
        bench.frames(3);
        REQUIRE(console.DockNode != nullptr);
        REQUIRE(console.DockNode->IsFloatingNode());

        // Drag the floating panel by its header onto the Inspector's node centre.
        const ImGuiWindow &inspector = bench.window("inspector");
        const ImGuiDockNode *target = inspector.DockNode;
        REQUIRE(target != nullptr);
        const ImRect header = bar_of(*console.DockNode);
        const ImVec2 grab(header.Min.x + 20.0f, header.GetCenter().y);
        const ImVec2 centre(target->Pos.x + target->Size.x * 0.5f, target->Pos.y + target->Size.y * 0.5f);
        bench.drag(grab, centre, 20, ink);
        usize previewVertices = 0;
        usize previewMagenta = 0;
        for (int frame = 0; frame < 4; ++frame) {
            bench.mouse(centre, true);
            const ImRect area(target->Pos, ImVec2(target->Pos.x + target->Size.x, target->Pos.y + target->Size.y));
            const ImDrawList *foreground = ImGui::GetForegroundDrawList(ImGui::GetMainViewport());
            for (const ImDrawVert &vertex : foreground->VtxBuffer) {
                previewVertices += area.Contains(vertex.pos) ? 1u : 0u;
                previewMagenta += is_magenta(vertex.col) ? 1u : 0u;
            }
            ink += bench.canary_ink_in_bars();
        }
        CHECK(previewVertices > 0);
        CHECK(previewMagenta == 0);
        bench.mouse(centre, false);
        bench.frames(3);
        CHECK(ink == 0);
        CHECK(console.DockNode == inspector.DockNode);
        CHECK(bench.canary_ink_in_bars() == 0);
    }

    TEST_CASE("editor_panel - a header action is a kit item at the bar's trailing edge that wins the hover") {
        chrome_bench bench{};
        bench.frames(3);
        decorated_panel &panel = bench.decorated();
        panel.set_actions({"plus", "minus"});
        bench.frames(4);
        const ImGuiWindow &window = bench.window(DECORATED);
        REQUIRE(window.DockNode != nullptr);
        REQUIRE(window.DockNode->Windows.Size == 1);
        const ImRect bar = bar_of(*window.DockNode);
        const kit::token_set &tokens = bench.kit().tokens();
        const std::span<const kit::header_action_state> actions = panel.chrome().header_actions();
        REQUIRE(actions.size() == 2);
        const u64 frame = static_cast<u64>(ImGui::GetFrameCount());
        const f32 size = tokens.px(kit::metric::HEADER_ACTION);
        const f32 gap = tokens.px(kit::metric::GAP_HEADER);
        CHECK(actions[0].frame == frame);
        CHECK(actions[0].icon == "action.add");
        // From the edge inwards, the first one outermost, PAD_CONTROL from the edge and GAP_HEADER apart.
        CHECK(actions[0].bounds.max.x == doctest::Approx(bar.Max.x - tokens.px(kit::metric::PAD_CONTROL)));
        CHECK(actions[0].bounds.width() == doctest::Approx(size));
        CHECK(actions[0].bounds.height() == doctest::Approx(size));
        CHECK(actions[1].bounds.max.x == doctest::Approx(actions[0].bounds.min.x - gap));
        CHECK(actions[0].bounds.min.y >= bar.Min.y);
        CHECK(actions[0].bounds.max.y <= bar.Max.y);
        // Recorded with its accessible name; painted with the header.
        const kit::record_item *add = bench.kit().record().find("plus");
        REQUIRE(add != nullptr);
        CHECK(add->kind == kit::widget_kind::ICON_BUTTON);
        CHECK(bench.kit().record().text_of(*add) == "Add plus");
        const kit::rect &bounds = actions[0].bounds;
        const ImRect addRect(bounds.min.x, bounds.min.y, bounds.max.x, bounds.max.y);
        CHECK(vertices_of(addRect, packed(tokens, kit::colour_token::BODY_TEXT)) > 0);

        // Under the pointer it takes the hover from the title bar and the tab under it.
        const ImVec2 centre = addRect.GetCenter();
        const ImGuiDockNode *node = window.DockNode;
        const ImVec2 nodeBefore = node->Pos;
        bench.mouse(centre, false);
        bench.mouse(centre, false);
        add = bench.kit().record().find("plus");
        REQUIRE(add != nullptr);
        const ImGuiID addId = add->id;
        CHECK(add->has(kit::item_state_flags::HOVERED));
        CHECK(GImGui->HoveredId == addId);
        CHECK(vertices_of(addRect, packed(tokens, kit::colour_token::GHOST_HOVERED)) > 0);
        // A click presses it once: the action, not the bar under it, takes the press.
        bench.mouse(centre, true);
        CHECK(GImGui->ActiveId == addId);
        CHECK_FALSE(panel.pressed("plus"));
        bench.mouse(centre, false);
        CHECK(panel.pressed("plus"));
        CHECK_FALSE(panel.pressed("minus"));
        bench.frame();
        CHECK_FALSE(panel.pressed("plus"));
        // A drag that starts on it, well past ImGui's drag threshold, neither moves nor undocks the panel's node, and
        // a release away from it presses nothing.
        const f32 reach = ImGui::GetIO().MouseDragThreshold + 16.0f;
        bench.mouse(centre, true);
        bench.mouse(ImVec2(centre.x - reach, centre.y + 4.0f), true);
        bench.mouse(ImVec2(centre.x - reach * 2.0f, centre.y + 4.0f), true);
        CHECK(GImGui->MovingWindow == nullptr);
        CHECK(window.DockNode == node);
        CHECK(node->Windows.Size == 1);
        CHECK(node->Pos.x == doctest::Approx(nodeBefore.x));
        CHECK(node->Pos.y == doctest::Approx(nodeBefore.y));
        bench.mouse(ImVec2(centre.x - reach * 2.0f, centre.y + 4.0f), false);
        CHECK_FALSE(panel.pressed("plus"));
        bench.frame();
        CHECK(node->Pos.x == doctest::Approx(nodeBefore.x));
        CHECK(node->Pos.y == doctest::Approx(nodeBefore.y));
        // Keyboard activation presses it too; disabled, nothing does.
        ImGui::ActivateItemByID(addId);
        bench.frame();
        CHECK(panel.pressed("plus"));
        panel.set_actions_disabled(true);
        bench.frame();
        ImGui::ActivateItemByID(addId);
        bench.frames(2);
        CHECK_FALSE(panel.pressed("plus"));
        CHECK(panel.chrome().header_actions()[0].disabled);
        CHECK(vertices_of(addRect, packed(tokens, kit::colour_token::DISABLED_TEXT)) > 0);
        CHECK(bench.canary_ink_in_bars() == 0);
    }

    TEST_CASE("regression - a header action in the dock bar shows the hand, and the forbidden sign while disabled") {
        chrome_bench bench{};
        bench.frames(3);
        decorated_panel &panel = bench.decorated();
        panel.set_actions({"plus"});
        bench.frames(4);
        const std::span<const kit::header_action_state> actions = panel.chrome().header_actions();
        REQUIRE(actions.size() == 1);
        const ImVec2 centre(actions[0].bounds.centre().x, actions[0].bounds.centre().y);
        bench.mouse(centre, false);
        bench.mouse(centre, false);
        const kit::record_item *plus = bench.kit().record().find("plus");
        REQUIRE(plus != nullptr);
        CHECK(plus->has(kit::item_state_flags::HOVERED));
        CHECK(ImGui::GetMouseCursor() == ImGuiMouseCursor_Hand);
        panel.set_actions_disabled(true);
        bench.frames(2);
        CHECK(panel.chrome().header_actions()[0].disabled);
        CHECK(ImGui::GetMouseCursor() == ImGuiMouseCursor_NotAllowed);
        // Off the action, over the bar: the arrow.
        bench.mouse(ImVec2(centre.x - 80.0f, centre.y), false);
        bench.mouse(ImVec2(centre.x - 80.0f, centre.y), false);
        CHECK(ImGui::GetMouseCursor() == ImGuiMouseCursor_Arrow);
    }

    TEST_CASE("editor_panel - in a node of several panels the shown one's actions end the bar, over no tab's label") {
        chrome_bench bench{};
        bench.frames(2);
        bench.dock(DECORATED, bench.window("persist").DockNode->ID);
        decorated_panel &panel = bench.decorated();
        panel.set_actions({"plus"});
        bench.frames(4);
        const ImGuiWindow &window = bench.window(DECORATED);
        REQUIRE(window.DockNode != nullptr);
        REQUIRE(window.DockNode->Windows.Size > 1);
        // A panel docked into a node appears as its selected tab.
        REQUIRE(window.DockNode->VisibleWindow == &window);
        const u64 frame = static_cast<u64>(ImGui::GetFrameCount());
        REQUIRE(panel.chrome().header_actions().size() == 1);
        const kit::header_action_state &action = panel.chrome().header_actions()[0];
        CHECK(action.frame == frame);
        const ImRect bar = bar_of(*window.DockNode);
        const kit::token_set &tokens = bench.kit().tokens();
        CHECK(action.bounds.max.x == doctest::Approx(bar.Max.x - tokens.px(kit::metric::PAD_CONTROL)));
        // Nothing of the tabs' labels is painted under or beside the action.
        const ImRect end(action.bounds.min.x - tokens.px(kit::metric::GAP_HEADER), bar.Min.y, bar.Max.x, bar.Max.y);
        CHECK(vertices_of(end, packed(tokens, kit::colour_token::MUTED)) == 0);
        CHECK(vertices_of(end, packed(tokens, kit::colour_token::STRONG)) == 0);

        // Behind another tab the panel shows no action.
        ImGui::FocusWindow(&bench.window("persist"));
        bench.frames(3);
        REQUIRE(window.DockNode->VisibleWindow != &window);
        CHECK(panel.chrome().header_actions()[0].frame != static_cast<u64>(ImGui::GetFrameCount()));
        CHECK(bench.canary_ink_in_bars() == 0);
    }

    TEST_CASE("editor_panel - a decoration shows in the frame it is published and sizes its tab from the next") {
        chrome_bench bench{};
        bench.frames(2);
        bench.dock(DECORATED, bench.window("persist").DockNode->ID);
        decorated_panel &panel = bench.decorated();
        bench.frames(4);
        const ImGuiWindow &window = bench.window(DECORATED);
        REQUIRE(window.DockNode != nullptr);
        REQUIRE(window.DockNode->Windows.Size > 1);
        const kit::token_set &tokens = bench.kit().tokens();
        const f32 plain = window.DC.DockTabItemRect.GetWidth();
        CHECK(plain == doctest::Approx(panel.chrome().tab_width()));

        // The badge, the connected dot and the unsaved dot are painted in the very next frame...
        panel.set_badge("7");
        panel.set_dot(true);
        panel.set_unsaved(true);
        bench.frame();
        const ImRect bar = bar_of(*window.DockNode);
        const ImRect tab(window.DC.DockTabItemRect.Min, ImVec2(bar.Max.x, bar.Max.y));
        CHECK(vertices_of(tab, packed(tokens, kit::colour_token::PERSIST_SOFT)) > 0);
        CHECK(vertices_of(tab, packed(tokens, kit::colour_token::ONLINE)) > 0);
        CHECK(vertices_of(tab, packed(tokens, kit::colour_token::PLAY)) > 0);
        const kit::record_item *item = bench.kit().record().find(DECORATED);
        REQUIRE(item != nullptr);
        CHECK(bench.kit().record().text_of(*item) == "Decorated 7");
        // ...and the tab takes the decoration's width in the frame after (ImGui lays the bar out before the panels).
        const f32 decorated = panel.chrome().tab_width();
        const kit::text_metrics &metrics = bench.kit().metrics();
        CHECK(decorated == doctest::Approx(kit::tab_width("Decorated", panel.chrome().decoration(), metrics, tokens)));
        CHECK(decorated > plain);
        bench.frame();
        CHECK(window.DC.DockTabItemRect.GetWidth() == doctest::Approx(decorated));

        // A tab behind another keeps its decoration current: decorate() runs whether or not the tab is shown.
        ImGui::FocusWindow(&bench.window("persist"));
        bench.frames(2);
        REQUIRE(window.DockNode->VisibleWindow != &window);
        panel.set_badge("8", kit::tone::PLAY);
        bench.frame();
        item = bench.kit().record().find(DECORATED);
        REQUIRE(item != nullptr);
        CHECK(bench.kit().record().text_of(*item) == "Decorated 8");
        CHECK(item->text == kit::colour_token::MUTED);
        const ImRect hidden(window.DC.DockTabItemRect.Min, ImVec2(window.DC.DockTabItemRect.Max.x, bar.Max.y));
        CHECK(vertices_of(hidden, packed(tokens, kit::colour_token::PLAY_SOFT)) > 0);
        CHECK(bench.canary_ink_in_bars() == 0);
    }

    TEST_CASE("editor_panel - every panel draws its contents through the new draw_contents(context, shell)") {
        chrome_bench bench{};
        bench.frames(3);
        for (const panel_descriptor &descriptor : bench.workspace().panels().descriptors()) {
            REQUIRE(bench.workspace().open_panel(descriptor.name));
        }
        bench.frames(4);
        const u64 frame = static_cast<u64>(ImGui::GetFrameCount());
        for (const panel_descriptor &descriptor : bench.workspace().panels().descriptors()) {
            CAPTURE(descriptor.name);
            const editor_panel &panel = bench.panel(descriptor.name);
            CHECK(panel.is_open());
            CHECK(panel.chrome().frame() == frame);
            const ImGuiWindow &window = bench.window(descriptor.name);
            CHECK(window.LastFrameActive == ImGui::GetFrameCount());
            if (descriptor.name == "export") {
                // A prompt: never in a node, and without a title bar.
                CHECK(window.DockNode == nullptr);
                CHECK((window.Flags & ImGuiWindowFlags_NoTitleBar) != 0);
                continue;
            }
            if (descriptor.window) {
                // A window of its own (#492): never in a node.
                CHECK(window.DockNode == nullptr);
                CHECK((window.Flags & ImGuiWindowFlags_NoDocking) != 0);
                continue;
            }
            CHECK(panel.chrome().spacer_name());
            // In a node, with the chrome's bar: none has ImGui's title bar or buttons.
            REQUIRE(window.DockNode != nullptr);
            CHECK(window.DockIsActive);
            CHECK_FALSE(window.HasCloseButton);
            // Through a const node: the two are bit-fields, which only a const reference binds to.
            const ImGuiDockNode &node = *window.DockNode;
            CHECK_FALSE(node.HasCloseButton);
            CHECK_FALSE(node.HasWindowMenuButton);
        }
        CHECK(bench.decorated().draws() > 0);
        CHECK(bench.canary_ink_in_bars() == 0);
    }

    TEST_CASE("editor_panel - the tab bars' items are the kit's for the stock-item counter") {
        chrome_bench bench{};
        bench.frames(4);
        kit_test::kit_probe_scope probe = {};
        bench.frame();
        CHECK(probe.kit_items() > 0);
        // A tab reports its label, spacers and the identity: never as a stock item.
        for (const std::string &label : probe.stock_labels()) {
            CAPTURE(label);
            CHECK(label.find("\xEE\x80") == std::string::npos);
        }
    }

    TEST_CASE("editor_panel - Ctrl+Tab does not open ImGui's window list, which shows window names") {
        chrome_bench bench{};
        bench.frames(4);
        CHECK(GImGui->ConfigNavWindowingKeyNext == 0);
        CHECK(GImGui->ConfigNavWindowingKeyPrev == 0);
        ImGuiIO &io = ImGui::GetIO();
        io.AddKeyEvent(ImGuiMod_Ctrl, true);
        io.AddKeyEvent(ImGuiKey_LeftCtrl, true);
        bench.frame();
        io.AddKeyEvent(ImGuiKey_Tab, true);
        bench.frame();
        CHECK(GImGui->NavWindowingTarget == nullptr);
        io.AddKeyEvent(ImGuiKey_Tab, false);
        io.AddKeyEvent(ImGuiKey_LeftCtrl, false);
        io.AddKeyEvent(ImGuiMod_Ctrl, false);
        bench.frame();
    }

    TEST_CASE("editor_panel - a node whose tab bar a layout hid gets it back, without ImGui's unhide triangle") {
        chrome_bench bench{};
        bench.frames(4);
        ImGuiDockNode *column = bench.window("hierarchy").DockNode;
        REQUIRE(column != nullptr);
        // What the stock window menu's "Hide tab bar" left in a layout file.
        column->SetLocalFlags(column->LocalFlags | ImGuiDockNodeFlags_HiddenTabBar);
        REQUIRE(column->IsHiddenTabBar());
        bench.frames(3);
        CHECK_FALSE(column->IsHiddenTabBar());
        // The triangle would sit in the window's corner, over the bar.
        const ImGuiWindow &window = bench.window("hierarchy");
        const f32 bar = bench.kit().tokens().px(kit::metric::TAB_BAR);
        const ImRect corner(column->Pos, ImVec2(column->Pos.x + bar, column->Pos.y + bar));
        CHECK(ink_in(corner, *window.DrawList).magenta == 0);
        CHECK(bench.canary_ink_in_bars() == 0);
    }

    TEST_CASE("editor_panel - a right click on a tab or a header asks for the tab's context menu for one frame") {
        chrome_bench bench{};
        bench.frames(4);
        ImGuiIO &io = ImGui::GetIO();
        const auto right_click = [&](const ImVec2 &at) {
            bench.mouse(at, false);
            io.AddMouseButtonEvent(ImGuiMouseButton_Right, true);
            bench.frame();
            io.AddMouseButtonEvent(ImGuiMouseButton_Right, false);
            bench.frame();
        };
        right_click(bench.window("game").DC.DockTabItemRect.GetCenter());
        CHECK(bench.panel("game").chrome().tab_menu_requested());
        CHECK_FALSE(bench.panel("viewport").chrome().tab_menu_requested());
        bench.frame();
        CHECK_FALSE(bench.panel("game").chrome().tab_menu_requested());
        // The Hierarchy's header, away from its tab.
        const ImRect header = bar_of(*bench.window("hierarchy").DockNode);
        right_click(ImVec2(header.Max.x - 30.0f, header.GetCenter().y));
        CHECK(bench.panel("hierarchy").chrome().tab_menu_requested());
        // The panel's body is not its tab.
        const ImGuiDockNode &centre = *bench.window("viewport").DockNode;
        right_click(ImVec2(centre.Pos.x + centre.Size.x * 0.5f, centre.Pos.y + centre.Size.y * 0.5f));
        CHECK_FALSE(bench.panel("viewport").chrome().tab_menu_requested());
    }

    TEST_CASE("editor_panel - without the chrome font the panels keep their plain names and ImGui's own docking") {
        chrome_bench bench(1.0f, false);
        bench.frames(3);
        for (const std::string_view name : DEFAULT_PANELS) {
            CAPTURE(name);
            const editor_panel &panel = bench.panel(name);
            CHECK_FALSE(panel.chrome().spacer_name());
            CHECK(panel.window_name() == editor_panel::window_name_for(panel.title(), name));
        }
        // No DockingAlwaysTabBar: a panel opened afloat is a plain window, and nothing is painted over the tabs.
        decorated_panel &panel = bench.decorated();
        bench.frames(3);
        CHECK(bench.window(DECORATED).DockNode == nullptr);
        CHECK(panel.draws() > 0);
        CHECK(bench.kit().record().find("viewport") == nullptr);
    }

    TEST_CASE("editor_panel - ImGui's log gets the tabs' and headers' titles from the kit") {
        chrome_bench bench{};
        bench.frames(4);
        const std::string logged = bench.logged_frame();
        // ImGui logs the window names it lays the tabs out with, which are spacers; the kit logs the titles it paints.
        constexpr std::string_view TITLES[] = {
          "Scene", "Game", "Hierarchy", "Inspector", "Console",
        };
        for (const std::string_view title : TITLES) {
            CAPTURE(title);
            CHECK(logged.find(title) != std::string::npos);
        }
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // The tab's context menu

    TEST_CASE("editor_panel - a right click on a tab opens the kit's tab menu at the pointer, its four items enabled") {
        chrome_bench bench{};
        bench.frames(4);
        const ImGuiWindow &popup = open_tab_menu(bench, "game");
        // Its corner at the pointer (which ImGui keeps on whole pixels), below and to the right of it.
        const ImVec2 at = ImGui::GetIO().MousePos;
        CHECK(at.x == doctest::Approx(std::floor(tab_point(bench.window("game")).x)));
        CHECK(popup.Pos.x == doctest::Approx(at.x));
        CHECK(popup.Pos.y == doctest::Approx(at.y));
        // Close, Close others (the Scene shares the node), Undock (docked in the dockspace) and Reset layout, in this
        // order, each a kit row with its label.
        f32 previousTop = -1.0f;
        for (usize index = 0; index < std::size(TAB_MENU_ITEMS); ++index) {
            CAPTURE(TAB_MENU_ITEMS[index]);
            const kit::record_item &item = tab_menu_item(bench, TAB_MENU_ITEMS[index]);
            CHECK(item.kind == kit::widget_kind::MENU_ITEM);
            CHECK(bench.kit().record().text_of(item) == TAB_MENU_LABELS[index]);
            CHECK_FALSE(item.has(kit::item_state_flags::DISABLED));
            CHECK(item.bounds.min.y > previousTop);
            CHECK(popup.Rect().Contains(ImVec2(item.bounds.centre().x, item.bounds.centre().y)));
            previousTop = item.bounds.min.y;
        }
        CHECK(bench.kit().record().count(kit::widget_kind::SEPARATOR) > 0);
        // The kit draws it: the popup surface and its edge (3.16.12, phase 3a), and no ImGui ink.
        const kit::token_set &tokens = bench.kit().tokens();
        CHECK(vertices_of(popup.Rect(), packed(tokens, kit::colour_token::POPUP)) > 0);
        CHECK(vertices_of(popup.Rect(), packed(tokens, kit::colour_token::POPUP_LINE)) > 0);
        CHECK(ink_in(popup.Rect(), *popup.DrawList).magenta == 0);
        // Nothing is acted on while it is open.
        bench.frames(2);
        CHECK(open_popup_window() == &popup);
        CHECK(bench.panel("game").is_open());
        CHECK(bench.panel("viewport").is_open());
        CHECK_FALSE(bench.workspace().layout_reset_pending());
    }

    TEST_CASE("editor_panel - Close hides the panel, and opening it again docks it back in its node, shown") {
        chrome_bench bench{};
        bench.frames(4);
        editor_panel &game = bench.panel("game");
        const ImGuiWindow &window = bench.window("game");
        const ImGuiDockNode *centre = bench.window("viewport").DockNode;
        REQUIRE(window.DockNode == centre);
        (void) open_tab_menu(bench, "game");
        bench.click_item("close");
        CHECK_FALSE(game.is_open());
        CHECK(bench.panel("viewport").is_open());
        CHECK(open_popup_window() == nullptr);
        // ImGui still drew the tab in the frame the item was pressed: the kit decorated it.
        CHECK(bench.kit().record().find("game") != nullptr);
        bench.frames(2);
        CHECK(window.LastFrameActive < ImGui::GetFrameCount());
        CHECK(centre->Windows.Size == 1);
        CHECK(centre->Windows[0] == &bench.window("viewport"));
        CHECK(bench.canary_ink_in_bars() == 0);

        // The Window menu shows it again: back in its node as its shown tab.
        REQUIRE(bench.workspace().open_panel("game"));
        bench.frames(3);
        CHECK(game.is_open());
        CHECK(window.DockNode == centre);
        CHECK(centre->VisibleWindow == &window);
        CHECK(bench.canary_ink_in_bars() == 0);
    }

    TEST_CASE("editor_panel - every panel closes from its tab menu and opens again where it was") {
        chrome_bench bench{};
        bench.frames(3);
        std::vector<std::string> names = {};
        for (const panel_descriptor &descriptor : bench.workspace().panels().descriptors()) {
            // A prompt has no tab (its Cancel closes it), and neither has a window of its own (#492).
            if (descriptor.name != "export" && !descriptor.window) {
                names.push_back(descriptor.name);
            }
        }
        for (const std::string &name : names) {
            CAPTURE(name);
            REQUIRE(bench.workspace().open_panel(name));
            bench.frames(4);
            editor_panel &panel = bench.panel(name);
            const u32 node = panel.chrome().dock_node();
            CHECK(node != 0);
            (void) open_tab_menu(bench, name);
            CHECK(tab_menu_enabled(bench, "close"));
            bench.click_item("close");
            CHECK_FALSE(panel.is_open());
            bench.frames(2);
            CHECK(bench.window(name).LastFrameActive < ImGui::GetFrameCount());
            REQUIRE(bench.workspace().open_panel(name));
            bench.frames(4);
            CHECK(bench.window(name).LastFrameActive == ImGui::GetFrameCount());
            CHECK(panel.chrome().dock_node() == node);
        }
        CHECK(bench.canary_ink_in_bars() == 0);
    }

    TEST_CASE("editor_panel - Close others hides the other panels of the node only") {
        chrome_bench bench{};
        bench.frames(4);
        // The bottom left node holds Assets and Persist (Profiler and History are closed by default).
        const ImGuiDockNode *node = bench.window("persist").DockNode;
        REQUIRE(node != nullptr);
        REQUIRE(bench.window("assets").DockNode == node);
        CHECK(bench.panel("persist").chrome().dock_node() == node->ID);
        (void) open_tab_menu(bench, "persist");
        CHECK(tab_menu_enabled(bench, "close_others"));
        bench.click_item("close_others");
        CHECK(bench.panel("persist").is_open());
        CHECK_FALSE(bench.panel("assets").is_open());
        constexpr std::string_view UNTOUCHED[] = {
          "viewport", "game", "hierarchy", "inspector", "console",
        };
        for (const std::string_view name : UNTOUCHED) {
            CAPTURE(name);
            CHECK(bench.panel(name).is_open());
        }
        bench.frames(2);
        CHECK(node->Windows.Size == 1);
        CHECK(node->VisibleWindow == &bench.window("persist"));
        // Alone now: nothing left to close.
        (void) open_tab_menu(bench, "persist");
        CHECK_FALSE(tab_menu_enabled(bench, "close_others"));
    }

    TEST_CASE("editor_panel - Undock centres a floating node and its old node keeps the other tabs") {
        chrome_bench bench{};
        bench.frames(4);
        REQUIRE(bench.workspace().open_panel("asset_properties"));
        bench.frames(2);
        const ImGuiWindow &inspector = bench.window("inspector");
        const ImGuiDockNode *column = inspector.DockNode;
        REQUIRE(column != nullptr);
        REQUIRE(bench.window("asset_properties").DockNode == column);
        const ImVec2 size = inspector.SizeFull;
        (void) open_tab_menu(bench, "inspector");
        CHECK(tab_menu_enabled(bench, "undock"));
        bench.click_item("undock");
        usize ink = 0;
        for (int frame = 0; frame < 4; ++frame) {
            bench.frame();
            ink += bench.canary_ink_in_bars();
        }
        CHECK(ink == 0);
        CHECK(bench.panel("inspector").is_open());
        REQUIRE(inspector.DockNode != nullptr);
        CHECK(inspector.DockIsActive);
        CHECK(inspector.DockNode->IsFloatingNode());
        CHECK(inspector.DockNode->Windows.Size == 1);
        CHECK(bench.panel("inspector").chrome().dock_node() == inspector.DockNode->ID);
        CHECK_FALSE(bench.panel("inspector").chrome().can_undock());
        // The column keeps Properties, now its shown tab.
        CHECK(bench.window("asset_properties").DockNode == column);
        CHECK(column->VisibleWindow == &bench.window("asset_properties"));
        const ImGuiViewport &viewport = *ImGui::GetMainViewport();
        CHECK(inspector.SizeFull.x == doctest::Approx(size.x));
        CHECK(inspector.SizeFull.y == doctest::Approx(std::min(size.y, kit::FLOATING_PANEL_HEIGHT)));
        CHECK(inspector.Pos.x == std::round(viewport.WorkPos.x + (viewport.WorkSize.x - size.x) * 0.5f));
        CHECK(inspector.Pos.y == std::round(viewport.WorkPos.y + (viewport.WorkSize.y - inspector.SizeFull.y) * 0.5f));
    }

    TEST_CASE("editor_panel - Undock brings Console forward and leaves AI Session in its bottom corner") {
        for (const f32 scale : {1.0f, 1.5f}) {
            CAPTURE(scale);
            chrome_bench bench(scale);
            bench.frames(4);
            REQUIRE(bench.workspace().open_panel("ai_session"));
            bench.frames(3);
            const ImGuiWindow &console = bench.window("console");
            const ImGuiWindow &session = bench.window("ai_session");
            const auto *bottom = console.DockNode;
            REQUIRE(bottom != nullptr);
            REQUIRE(session.DockNode == bottom);
            const ImVec2 before = console.SizeFull;
            (void) open_tab_menu(bench, "console");
            bench.click_item("undock");
            bench.frames(4);
            REQUIRE(console.DockNode != nullptr);
            CHECK(console.DockNode->IsFloatingNode());
            REQUIRE(session.DockNode == bottom);
            CHECK(bottom->VisibleWindow == &session);
            const ImGuiViewport &view = *ImGui::GetMainViewport();
            const f32 width = std::min(before.x, std::round(kit::FLOATING_PANEL_WIDTH * bench.kit().tokens().scale));
            CHECK(console.SizeFull.x == doctest::Approx(width));
            CHECK(console.SizeFull.y == doctest::Approx(before.y));
            CHECK(console.Pos.x == std::round(view.WorkPos.x + (view.WorkSize.x - width) * 0.5f));
            CHECK(console.Pos.y == std::round(view.WorkPos.y + (view.WorkSize.y - before.y) * 0.5f));
            if (scale == 1.0f) {
                CHECK(console.Pos.y + console.SizeFull.y <= session.Pos.y);
            }
            REQUIRE(GImGui->NavWindow != nullptr);
            CHECK(GImGui->NavWindow->RootWindow == &console);
            CHECK(ImGui::FindWindowDisplayIndex(console.RootWindowDockTree) >
              ImGui::FindWindowDisplayIndex(session.RootWindowDockTree));
        }
    }

    TEST_CASE("editor_panel - Close others and Undock are disabled where they cannot act, and never act then") {
        chrome_bench bench{};
        bench.frames(4);
        // The Hierarchy is alone in its column of the dockspace: nothing to close beside it, but it can leave.
        (void) open_tab_menu(bench, "hierarchy");
        CHECK(tab_menu_enabled(bench, "close"));
        CHECK_FALSE(tab_menu_enabled(bench, "close_others"));
        CHECK(tab_menu_enabled(bench, "undock"));
        CHECK(tab_menu_enabled(bench, "reset_layout"));
        bench.click_item("undock");
        bench.frames(4);
        const ImGuiWindow &window = bench.window("hierarchy");
        REQUIRE(window.DockNode != nullptr);
        REQUIRE(window.DockNode->IsFloatingNode());
        const ImGuiDockNode *floating = window.DockNode;
        const ImVec2 position = window.Pos;

        // Alone in a floating node: undocking would change nothing.
        (void) open_tab_menu(bench, "hierarchy");
        CHECK(tab_menu_enabled(bench, "close"));
        CHECK_FALSE(tab_menu_enabled(bench, "close_others"));
        CHECK_FALSE(tab_menu_enabled(bench, "undock"));
        // Disabled rows take no click and no activation by id.
        const ImGuiID undock = tab_menu_item(bench, "undock").id;
        bench.click_item("undock");
        ImGui::ActivateItemByID(undock);
        bench.frames(3);
        CHECK(window.DockNode == floating);
        CHECK(window.Pos.x == doctest::Approx(position.x));
        CHECK(window.Pos.y == doctest::Approx(position.y));
        CHECK(bench.panel("hierarchy").is_open());
        // The kit refuses it too.
        kit::dock_chrome chrome{};
        CHECK_FALSE(chrome.undock(bench.panel("hierarchy").chrome()));
    }

    TEST_CASE("editor_panel - Reset layout in a tab menu rebuilds the default layout") {
        chrome_bench bench{};
        bench.frames(4);
        REQUIRE(bench.workspace().default_layouts_built() == 1);
        bench.panel("console").set_open(false);
        bench.frames(2);
        (void) open_tab_menu(bench, "game");
        bench.click_item("reset_layout");
        bench.frames(2);
        CHECK(bench.workspace().default_layouts_built() == 2);
        CHECK(bench.panel("console").is_open());
        CHECK(bench.panel("game").is_open());
    }

    TEST_CASE("editor_panel - the tab menu takes the keyboard: Down and Enter choose, Escape closes it untouched") {
        chrome_bench bench{};
        // As the engine's ImGui layer sets it up.
        ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        bench.frames(4);
        const ImGuiWindow &popup = open_tab_menu(bench, "game");
        CHECK(GImGui->NavWindow == &popup);
        // The menu opens on Close: Down moves to Close others, and Enter chooses it.
        bench.key(ImGuiKey_DownArrow);
        CHECK(GImGui->NavId == tab_menu_item(bench, "close_others").id);
        bench.key(ImGuiKey_Enter);
        CHECK(open_popup_window() == nullptr);
        CHECK_FALSE(bench.panel("viewport").is_open());
        CHECK(bench.panel("game").is_open());

        // Escape closes it, and nothing is closed.
        bench.frames(2);
        (void) open_tab_menu(bench, "console");
        bench.key(ImGuiKey_Escape);
        CHECK(open_popup_window() == nullptr);
        CHECK(bench.panel("console").is_open());
        CHECK(bench.workspace().open_panel_count() == std::size(DEFAULT_PANELS) - 1);
    }

    TEST_CASE("editor_panel - on the start screen the Themes panel closes from its tab menu, Reset layout disabled") {
        chrome_bench bench(1.0f, true, false);
        REQUIRE_FALSE(bench.editor().context().has_project());
        bench.frames(2);
        REQUIRE(bench.workspace().open_panel(theme_editor_panel::REGISTRY_NAME));
        bench.frames(4);
        editor_panel &themes = bench.panel(theme_editor_panel::REGISTRY_NAME);
        (void) open_tab_menu(bench, theme_editor_panel::REGISTRY_NAME);
        CHECK(tab_menu_enabled(bench, "close"));
        CHECK_FALSE(tab_menu_enabled(bench, "close_others"));
        CHECK_FALSE(tab_menu_enabled(bench, "undock"));
        CHECK_FALSE(tab_menu_enabled(bench, "reset_layout"));
        // A reset now would rebuild the next project's layout: it is never asked for, and the menu stays open.
        ImGui::ActivateItemByID(tab_menu_item(bench, "reset_layout").id);
        bench.frames(2);
        CHECK_FALSE(bench.workspace().layout_reset_pending());
        REQUIRE(open_popup_window() != nullptr);
        bench.click_item("close");
        CHECK_FALSE(themes.is_open());
        bench.frames(2);
        CHECK(bench.window(theme_editor_panel::REGISTRY_NAME).LastFrameActive < ImGui::GetFrameCount());
    }

    TEST_CASE("editor_panel - without the chrome font a right click on ImGui's own tab still opens the tab menu") {
        chrome_bench bench(1.0f, false);
        bench.frames(4);
        REQUIRE_FALSE(bench.panel("game").chrome().spacer_name());
        (void) open_tab_menu(bench, "game");
        bench.click_item("close");
        CHECK_FALSE(bench.panel("game").is_open());
        // A panel without a registry name has no menu: it has no window the workspace knows.
        CHECK(bench.panel("viewport").is_open());
    }

    TEST_CASE("editor_panel - the tab menu closes when its panel goes while it is open") {
        chrome_bench bench{};
        bench.frames(4);
        (void) open_tab_menu(bench, "game");
        bench.panel("game").set_open(false);
        bench.frames(2);
        CHECK(open_popup_window() == nullptr);
        CHECK(bench.panel("viewport").is_open());
    }

    TEST_CASE("editor_panel - the dock chrome draws no ImGui ink and no stock item in every built-in theme, at 100 and "
      "150 % [kit_conformance]") {
        for (const f32 scale : {1.0f, 1.5f}) {
            CAPTURE(scale);
            chrome_bench bench(scale);
            bench.frames(4);
            // The default layout has docked nodes of several tabs and the Hierarchy's single-panel header. Added: a
            // decorated panel (icon, badge, both dots and a header action) as a tab beside Persist, the Console
            // floating in a node of its own, and the Inspector's column, with Properties as its second tab, narrowed
            // until its tabs shrink.
            REQUIRE(bench.workspace().open_panel("asset_properties"));
            bench.frames(2);
            decorated_panel &decorated = bench.decorated();
            decorated.set_icon("entity.scene");
            decorated.set_badge("12");
            decorated.set_dot(true);
            decorated.set_unsaved(true);
            decorated.set_actions({"add"});
            bench.dock(DECORATED, bench.window("persist").DockNode->ID);
            const std::string console = editor_panel::window_name_for("", "console");
            ImGui::DockBuilderDockWindow(console.c_str(), 0);
            const ImGuiDockNode *inspector = bench.window("inspector").DockNode;
            REQUIRE(inspector != nullptr);
            const ImGuiID column = inspector->ID;
            ImGui::DockBuilderSetNodeSize(column, ImVec2(std::round(110.0f * scale), inspector->Size.y));
            bench.frames(4);
            const ImGuiWindow &floating = bench.window("console");
            REQUIRE(floating.DockNode != nullptr);
            CHECK(floating.DockNode->IsFloatingNode());
            const ImGuiDockNode *narrow = ImGui::DockBuilderGetNode(column);
            REQUIRE(narrow != nullptr);
            REQUIRE(narrow->TabBar != nullptr);
            CHECK(narrow->TabBar->WidthAllTabsIdeal > narrow->TabBar->BarRect.GetWidth());
            REQUIRE(bench.window(DECORATED).DockNode == bench.window("persist").DockNode);
            for (const std::string_view name : kit_test::builtin_theme_names()) {
                CAPTURE(name);
                bench.editor().context().themes().request(name);
                bench.frames(2);
                REQUIRE(bench.kit().applied_theme().has_value());
                REQUIRE(bench.kit().applied_theme()->name == name);
                CHECK(bench.kit().tokens().px(kit::metric::TAB_BAR) == std::round(28.0f * scale));
                chrome_item_probe probe{};
                bench.frame();
                CHECK(probe.stockItems == 0);
                for (const std::string &label : probe.stockLabels) {
                    MESSAGE("stock item in a dock host: ", label);
                }
                CHECK(probe.kitItems > 0);
                CHECK(bench.canary_ink_in_bars() == 0);
                // The decoration is the theme's: the badge on persistSoft, the header's head fill.
                const kit::token_set &tokens = bench.kit().tokens();
                CHECK(vertices_of(bar_of(*floating.DockNode), packed(tokens, kit::colour_token::HEAD)) > 0);
                const ImRect tab = bench.window(DECORATED).DC.DockTabItemRect;
                CHECK(vertices_of(tab, packed(tokens, kit::colour_token::PERSIST_SOFT)) > 0);
            }
        }
    }

    TEST_CASE("editor_panel - the tab menu draws no ImGui ink and no stock item in every built-in theme, at 100 and "
      "150 % [kit_conformance]") {
        for (const f32 scale : {1.0f, 1.5f}) {
            chrome_bench bench(scale);
            ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
            bench.frames(3);
            for (const std::string_view name : kit_test::builtin_theme_names()) {
                CAPTURE(name);
                CAPTURE(scale);
                bench.editor().context().themes().request(name);
                bench.frames(2);
                REQUIRE(bench.kit().applied_theme().has_value());
                REQUIRE(bench.kit().applied_theme()->name == name);
                // The Hierarchy alone in its column: a disabled item and the separator too.
                ImGuiWindow &popup = open_tab_menu(bench, "hierarchy");
                popup_item_probe probe{};
                bench.frame();
                CHECK(probe.stockItems == 0);
                CHECK(probe.kitItems >= std::size(TAB_MENU_ITEMS));
                CHECK_FALSE(tab_menu_enabled(bench, "close_others"));
                CHECK(ink_in(popup.Rect(), *popup.DrawList).magenta == 0);
                CHECK(ink_in(popup.Rect(), *ImGui::GetForegroundDrawList(ImGui::GetMainViewport())).magenta == 0);
                CHECK(bench.canary_ink_in_bars() == 0);
                bench.key(ImGuiKey_Escape);
                REQUIRE(open_popup_window() == nullptr);
            }
        }
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Panels' header actions

    TEST_CASE("editor_panel - the Hierarchy's header action offers Create, under the primary selection") {
        chrome_bench bench{};
        bench.frames(4);
        const kit::panel_chrome &chrome = bench.panel("hierarchy").chrome();
        REQUIRE(chrome.header_actions().size() == 1);
        const kit::header_action_state &action = chrome.header_actions()[0];
        CHECK(action.frame == static_cast<u64>(ImGui::GetFrameCount()));
        CHECK(action.icon == "action.add");
        const kit::record_item *add = bench.kit().record().find("add");
        REQUIRE(add != nullptr);
        CHECK(add->kind == kit::widget_kind::ICON_BUTTON);
        CHECK(bench.kit().record().text_of(*add) == "Add an entity");
        // In the Hierarchy's header, at its trailing edge.
        const ImRect header = bar_of(*bench.window("hierarchy").DockNode);
        CHECK(header.Contains(ImVec2(add->bounds.centre().x, add->bounds.centre().y)));

        editor_test::headless_editor &editor = bench.editor();
        const std::string parent = editor.create_entity("Parent");
        (void) editor.ok("selection.set", core::json::object({{"entities", core::json::array({parent})}}));
        const u32 before = editor.context().world().entity_count();
        // The button opens the Create menu, and its first choice creates (#489).
        bench.click_item("add");
        bench.frames(3);
        CHECK(editor.context().world().entity_count() == before);
        bench.click_item("empty");
        CHECK(editor.context().world().entity_count() == before + 1);
        const ecs::entity parentEntity = editor.scene().find_guid(*core::uuid::parse(parent));
        CHECK(editor.scene().tree().children_of(parentEntity).size() == 1);
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Review fixes of phase 2

    TEST_CASE("editor_panel - a right drag that began elsewhere asks for no tab menu where it is released") {
        chrome_bench bench{};
        bench.frames(4);
        ImGuiIO &io = ImGui::GetIO();
        // The Scene view's orbit: the right button goes down over its picture and comes up over a tab or a header.
        const ImGuiDockNode &centre = *bench.window("viewport").DockNode;
        const ImVec2 picture(centre.Pos.x + centre.Size.x * 0.5f, centre.Pos.y + centre.Size.y * 0.5f);
        const ImRect header = bar_of(*bench.window("hierarchy").DockNode);
        const ImRect console = bar_of(*bench.window("console").DockNode);
        const ImVec2 releases[] = {
          bench.window("viewport").DC.DockTabItemRect.GetCenter(),
          bench.window("game").DC.DockTabItemRect.GetCenter(),
          ImVec2(header.Max.x - 30.0f, header.GetCenter().y),
          console.GetCenter(),
        };
        for (const ImVec2 &release : releases) {
            CAPTURE(release.x);
            CAPTURE(release.y);
            bench.mouse(picture, false);
            io.AddMouseButtonEvent(ImGuiMouseButton_Right, true);
            bench.frame();
            bench.mouse(ImVec2((picture.x + release.x) * 0.5f, (picture.y + release.y) * 0.5f), false);
            bench.mouse(release, false);
            io.AddMouseButtonEvent(ImGuiMouseButton_Right, false);
            bench.frame();
            for (const std::string_view name : DEFAULT_PANELS) {
                CAPTURE(name);
                CHECK_FALSE(bench.panel(name).chrome().tab_menu_requested());
            }
            bench.frame();
            CHECK(open_popup_window() == nullptr);
        }
        // A right click there still asks for it.
        bench.right_click(bench.window("game").DC.DockTabItemRect.GetCenter());
        CHECK(bench.panel("game").chrome().tab_menu_requested());
    }

    TEST_CASE("editor_panel - the frame after a panel is hidden shows its node without its tab, the rest decorated") {
        chrome_bench bench{};
        bench.frames(4);
        const ImGuiDockNode *centre = bench.window("viewport").DockNode;
        REQUIRE(centre != nullptr);
        REQUIRE(centre->Windows.Size == 2);
        REQUIRE(centre->VisibleWindow == &bench.window("viewport"));
        const auto check_alone = [&](std::string_view gone, std::string_view kept, std::string_view title) {
            CAPTURE(gone);
            CHECK(centre->Windows.Size == 1);
            CHECK(ImGui::TabBarFindTabByID(centre->TabBar, bench.window(gone).TabId) == nullptr);
            CHECK(centre->VisibleWindow == &bench.window(kept));
            CHECK(bench.panel(kept).chrome().frame() == static_cast<u64>(ImGui::GetFrameCount()));
            const kit::record_item *shown = bench.kit().record().find(kept);
            REQUIRE(shown != nullptr);
            CHECK(bench.kit().record().text_of(*shown) == title);
            CHECK(bench.canary_ink_in_bars() == 0);
        };

        // Close in the tab's menu: the very next frame lays the bar out without the Scene's tab.
        (void) open_tab_menu(bench, "viewport");
        bench.click_item("close");
        REQUIRE_FALSE(bench.panel("viewport").is_open());
        bench.frame();
        check_alone("viewport", "game", "Game");
        // Shown again, it docks back in its place.
        REQUIRE(bench.workspace().open_panel("viewport"));
        bench.frames(3);
        REQUIRE(bench.window("viewport").DockNode == centre);
        REQUIRE(centre->Windows.Size == 2);

        // The Window menu hides a panel once the panels drew: it draws in the frame its item is chosen, and its tab
        // is gone in the next.
        bench.click_item("Window");
        bench.frame();
        const kit::record_item *item = recorded_kind(bench, "game", kit::widget_kind::MENU_ITEM);
        REQUIRE(item != nullptr);
        const ImVec2 at(item->bounds.centre().x, item->bounds.centre().y);
        bench.mouse(at, false);
        bench.mouse(at, true);
        bench.mouse(at, false);
        REQUIRE_FALSE(bench.panel("game").is_open());
        CHECK(bench.panel("game").chrome().frame() == static_cast<u64>(ImGui::GetFrameCount()));
        bench.frame();
        check_alone("game", "viewport", "Scene");
    }

    TEST_CASE("editor_panel - a tab running under its node's header actions ends in an ellipsis before them, uncut") {
        chrome_bench bench{};
        bench.frames(2);
        const ImGuiID column = bench.window("hierarchy").DockNode->ID;
        bench.dock("inspector", column);
        bench.frames(3);
        ImGui::FocusWindow(&bench.window("hierarchy"));
        bench.frames(2);
        // Narrow enough that the Hierarchy's action reaches into the Inspector's tab, wide enough that ImGui keeps
        // both tabs whole.
        const f32 tabs = bench.panel("hierarchy").chrome().tab_width() + bench.panel("inspector").chrome().tab_width();
        ImGui::DockBuilderSetNodeSize(column, ImVec2(tabs + 4.0f, bench.window("hierarchy").DockNode->Size.y));
        bench.frames(4);
        const ImGuiWindow &hierarchy = bench.window("hierarchy");
        const ImGuiWindow &inspector = bench.window("inspector");
        REQUIRE(hierarchy.DockNode == inspector.DockNode);
        const ImGuiDockNode &node = *hierarchy.DockNode;
        REQUIRE(node.VisibleWindow == &hierarchy);
        REQUIRE(node.TabBar->WidthAllTabsIdeal <= node.TabBar->BarRect.GetWidth());
        const std::span<const kit::header_action_state> actions = bench.panel("hierarchy").chrome().header_actions();
        REQUIRE(actions.size() == 1);
        REQUIRE(actions[0].frame == static_cast<u64>(ImGui::GetFrameCount()));
        const kit::token_set &tokens = bench.kit().tokens();
        const f32 limit = actions[0].bounds.min.x - tokens.px(kit::metric::GAP_HEADER);
        const ImRect tab = inspector.DC.DockTabItemRect;
        REQUIRE(tab.Max.x > limit);
        // The Inspector's label (muted, behind the Hierarchy) ends PAD_TAB before the cut, in an ellipsis: no glyph
        // reaches past that, so the clip cuts none.
        const f32 right = std::min(tab.Max.x - tokens.px(kit::metric::LINE_WIDTH), limit) -
          tokens.px(kit::metric::PAD_TAB);
        const ImRect bar = bar_of(node);
        const ImRect label(tab.Min.x, bar.Min.y, bar.Max.x, bar.Max.y);
        const ImU32 muted = packed(tokens, kit::colour_token::MUTED);
        f32 reached = tab.Min.x;
        usize glyphs = 0;
        for (const ImDrawVert &vertex : node.HostWindow->DrawList->VtxBuffer) {
            if (vertex.col == muted && label.Contains(vertex.pos)) {
                reached = std::max(reached, vertex.pos.x);
                ++glyphs;
            }
        }
        CHECK(glyphs > 0);
        CHECK(reached <= right + 0.5f);
        CHECK(bench.canary_ink_in_bars() == 0);
    }

    TEST_CASE("editor_panel - a header action's label shows in a tooltip once the pointer rests on it, disabled too") {
        chrome_bench bench{};
        bench.frames(4);
        // The Hierarchy's add, an icon alone in its header.
        const kit::record_item *add = bench.kit().record().find("add");
        REQUIRE(add != nullptr);
        bench.mouse(ImVec2(add->bounds.centre().x, add->bounds.centre().y), false);
        CHECK(label_with(bench, "Add an entity") == nullptr);
        bench.frames(40);
        const kit::record_item *tip = label_with(bench, "Add an entity");
        REQUIRE(tip != nullptr);
        CHECK(tip->role == kit::type_role::CAPTION);
        bench.mouse(ImVec2(800.0f, 500.0f), false);
        CHECK(label_with(bench, "Add an entity") == nullptr);

        // A disabled action says what it would do too.
        decorated_panel &panel = bench.decorated();
        panel.set_actions({"plus"});
        panel.set_actions_disabled(true);
        bench.frames(4);
        const std::span<const kit::header_action_state> actions = panel.chrome().header_actions();
        REQUIRE(actions.size() == 1);
        REQUIRE(actions[0].disabled);
        bench.mouse(ImVec2(actions[0].bounds.centre().x, actions[0].bounds.centre().y), false);
        bench.frames(40);
        CHECK(label_with(bench, "Add plus") != nullptr);
    }

    TEST_CASE("editor_panel - a panel's window scrolls by its body's font, as a plain window does, not the chrome's") {
        for (const f32 scale : {1.0f, 1.5f}) {
            CAPTURE(scale);
            chrome_bench bench(scale);
            bench.frames(4);
            // The toolbar's bar is a plain window begun in the body's font.
            const ImGuiWindow *plain = ImGui::FindWindowByName("##conjure_toolbar");
            REQUIRE(plain != nullptr);
            REQUIRE(plain->FontRefSize > 0.0f);
            // The chrome font is another size (12 px at 100 %), so a window begun in it would scroll otherwise.
            const ImFont *chromeFont = kit::find_chrome_font(*ImGui::GetIO().Fonts);
            REQUIRE(chromeFont != nullptr);
            REQUIRE(chromeFont->FontSize != doctest::Approx(plain->FontRefSize));
            for (const std::string_view name : DEFAULT_PANELS) {
                CAPTURE(name);
                CHECK(bench.window(name).FontRefSize == doctest::Approx(plain->FontRefSize));
            }
        }
    }
}
