#include "conjure/editor/ui/editor_workspace.h"

#include "editor/ui/own_layouts.h"
#include "editor/ui/prefab_screen.h"
#include "editor/ui/ui_common.h"

#include "conjure/editor/kit/containers.h"
#include "conjure/editor/kit/input.h"
#include "conjure/editor/kit/kit_context.h"
#include "conjure/editor/kit/popups.h"
#include "conjure/editor/kit/tokens.h"
#include "conjure/editor/log_category.h"
#include "conjure/editor/ui/panels/asset_properties_panel.h"
#include "conjure/editor/ui/panels/preferences_panel.h"
#include "conjure/editor/ui/panels/theme_editor_panel.h"

#include "conjure/assets/asset_database.h"
#include "conjure/core/error.h"
#include "conjure/core/uuid.h"
#include "conjure/core/vfs/file_system.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <format>
#include <limits>
#include <map>
#include <set>
#include <span>
#include <string>
#include <utility>

// The layout half of editor_workspace (docs/design/04_editor.md 3.14, D17): the layout file, the default layout and
// the open-panel section of the ini.

namespace conjure::editor::ui {

    namespace {
        constexpr const char *DOCKSPACE_NAME = "conjure_editor_dockspace";
        constexpr const char *SETTINGS_TYPE = "ConjurePanels";
        constexpr const char *SETTINGS_ENTRY = "Open";
        constexpr f32 MIN_WORK_EXTENT = 32.0f;      // a display smaller than this is degenerate (the 1x1 of no window)
        constexpr f32 MIN_REGION_SHARE = 0.05f;
        constexpr f32 MAX_SIDE_SHARE = 0.4f;        // a small window keeps a centre: no column takes more than this
        constexpr f32 MAX_BOTTOM_SHARE = 0.6f;
        constexpr f32 BASE_FONT_SIZE = 13.0f;       // the font size the default layout's pixel sizes are written for

        /// <summary>
        /// The current font size over BASE_FONT_SIZE: the default layout's scale without a kit context. 1 outside a
        /// frame and without an ImGui context.
        /// </summary>
        [[nodiscard]] f32 font_scale() noexcept {
            const ImGuiContext *current = ImGui::GetCurrentContext();
            if (current == nullptr || !(current->FontSize > 0.0f)) {
                return 1.0f;
            }
            return current->FontSize / BASE_FONT_SIZE;
        }

        /// <summary>
        /// A region's size in whole pixels: 'size' (at 100 %) times the kit's scale, rounded as the kit rounds its
        /// metrics, held to 'least' to 'most' of the 'available' pixels of the node it splits.
        /// </summary>
        [[nodiscard]] f32 region_pixels(f32 size, f32 scale, f32 available, f32 least, f32 most) noexcept {
            const f32 lowest = std::ceil(available * least);
            const f32 highest = std::max(lowest, std::floor(available * most));
            return std::clamp(std::round(size * scale), lowest, highest);
        }

        /// <summary>
        /// The ratio DockBuilderSplitNode takes to give a node exactly 'pixels' of the 'available' pixels a split
        /// shares (the node's extent less the splitter between its halves): ImGui truncates the share it computes for
        /// the node on the left or top and gives the other what is left, so a leading node (Left, Up) asks for half a
        /// pixel more and a trailing one (Right, Down) half a pixel less, which keeps a float's rounding off the cut.
        /// </summary>
        [[nodiscard]] f32 split_ratio(f32 pixels, f32 available, bool leading) noexcept {
            const f32 share = leading ? (pixels + 0.5f) / available : (pixels - 0.5f) / available;
            return std::clamp(share, 0.0f, 1.0f);
        }

        // The regions of the default layout and the panels in each, in tab order; the first is the tab shown (3.14).
        // Panels that do not exist yet, or are closed, are docked by name: they appear there when opened.
        constexpr std::array<const char *, 2> CENTRE_PANELS = {"viewport", "game"};
        constexpr std::array<const char *, 1> LEFT_PANELS = {"hierarchy"};
        constexpr std::array<const char *, 2> RIGHT_PANELS = {"inspector", "asset_properties"};
        constexpr std::array<const char *, 5> BOTTOM_LEFT_PANELS = {
          "assets", "persist", "profiler", "history", "priority_list",
        };
        constexpr std::array<const char *, 2> BOTTOM_RIGHT_PANELS = {"console", "ai_session"};

        // Each region's first panel: the tab the default layout shows in front.
        constexpr std::array<const char *, 5> FRONT_PANELS = {
            CENTRE_PANELS.front(), LEFT_PANELS.front(), RIGHT_PANELS.front(), BOTTOM_LEFT_PANELS.front(),
            BOTTOM_RIGHT_PANELS.front(),
        };

        // How many frames after a build the front tabs are brought forward at most: the windows dock into their
        // nodes as they next begin, and a node lays its new tabs out (selecting the last one added, or the focused
        // window's) in the frame after; a few frames settle it.
        constexpr u32 DEFAULT_TABS_FRAMES = 8;

        // How many frames bring_forward() tries to bring its panel forward at most: a panel it opened begins its
        // window in the next frame and joins its node's tab bar as it does (editor UX round 2, item 16).
        constexpr u32 FRONT_FRAMES = DEFAULT_TABS_FRAMES;

        /// <summary>
        /// The ImGui id of the window of the panel registered as 'name' ("<title>###<name>" hashes as "###<name>").
        /// </summary>
        [[nodiscard]] ImGuiID panel_window_id(std::string_view name) {
            const std::string label = editor_panel::window_name_for("", name);
            return ImHashStr(label.c_str());
        }

        void dock_new_panel(editor_workspace &workspace, std::string_view panel) {
            // A saved floating placement counts too. Only a panel unknown to this layout needs a first home.
            // The common path is every open panel in every frame. Hash its ### suffix without allocating.
            const ImGuiID id = ImHashStr(panel.data(), panel.size(), ImHashStr("###"));
            if (ImGui::FindWindowByID(id) != nullptr || ImGui::FindWindowSettingsByID(id) != nullptr) {
                return;
            }
            const std::array<std::span<const char *const>, 5> regions = {
                CENTRE_PANELS, LEFT_PANELS, RIGHT_PANELS, BOTTOM_LEFT_PANELS, BOTTOM_RIGHT_PANELS,
            };
            const auto home = panel.starts_with(asset_properties_panel::PICTURE_PREFIX) ?
              std::string_view(CENTRE_PANELS.front()) : panel;
            for (const auto region : regions) {
                if (std::ranges::find(region, home) == region.end()) {
                    continue;
                }
                // The region's leading tab is the default neighbour. A closed tab can still name a column
                // from the ini. Keep that column ahead of other tabs moved out of it.
                ImGuiID target = 0;
                for (const char *name : region) {
                    const ImGuiID other = panel_window_id(name);
                    const ImGuiWindow *window = ImGui::FindWindowByID(other);
                    const ImGuiWindowSettings *saved = ImGui::FindWindowSettingsByID(other);
                    const ImGuiID dock = window != nullptr ? window->DockId : saved != nullptr ? saved->DockId : 0;
                    ImGuiDockNode *node = dock != 0 ? ImGui::DockBuilderGetNode(dock) : nullptr;
                    if (node == nullptr || !node->IsLeafNode()) {
                        continue;
                    }
                    const editor_panel *neighbour = workspace.find_panel(name);
                    if (neighbour != nullptr && neighbour->is_open() && target == 0) {
                        target = dock;
                        break;
                    }
                    if (target == 0 && !ImGui::DockNodeGetRootNode(node)->IsFloatingNode()) {
                        target = dock;
                    }
                }
                if (target != 0) {
                    ImGui::SetNextWindowDockID(target);
                }
                break;
            }
        }

        /// <summary>
        /// Docks the named panels into a node in this tab order and makes the first one the node's visible tab.
        /// </summary>
        void dock_panels(std::span<const char *const> names, ImGuiID node) {
            for (usize order = 0; order < names.size(); ++order) {
                const std::string label = editor_panel::window_name_for("", names[order]);
                ImGui::DockBuilderDockWindow(label.c_str(), node);
                // DockBuilderDockWindow forgets the relative order; the tab order is given back explicitly.
                const ImGuiID windowId = ImHashStr(label.c_str());
                if (ImGuiWindow *window = ImGui::FindWindowByID(windowId); window != nullptr) {
                    window->DockOrder = static_cast<short>(order);
                } else if (ImGuiWindowSettings *settings = ImGui::FindWindowSettingsByID(windowId)) {
                    settings->DockOrder = static_cast<short>(order);
                }
            }
            ImGuiDockNode *dockNode = ImGui::DockBuilderGetNode(node);
            if (dockNode != nullptr && !names.empty()) {
                // A window's tab id is "#TAB" in the window's own id stack (ImGuiWindow's constructor).
                dockNode->SelectedTabId = ImHashStr("#TAB", 0, panel_window_id(names.front()));
            }
        }

        // The viewport after reserving the bars, before this frame has submitted them.
        [[nodiscard]] std::pair<ImVec2, ImVec2> layout_area() {
            const ImGuiViewport *viewport = ImGui::GetMainViewport();
            const kit::kit_context *kit = kit::current();
            const f32 menuBar = kit != nullptr ? kit::menu_bar_height(kit->tokens()) : 0.0f;
            const f32 above = menuBar + toolbar_panel::height();
            const f32 below = status_bar::height();
            const ImVec2 workPos(viewport->Pos.x, viewport->Pos.y + above);
            const ImVec2 workSize(viewport->Size.x, viewport->Size.y - above - below);
            return {workPos, workSize};
        }
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // The open-panel settings handler

    /// <summary>
    /// The ImGuiSettingsHandler of the workspace's own ini section, "[ConjurePanels][Open]" with one "<name>=0|1" line
    /// per panel: ImGui's ini keeps where a window is, not whether it is open. UserData is the workspace.
    /// </summary>
    struct workspace_settings_bridge {
        static void clear(ImGuiContext *context, ImGuiSettingsHandler *handler) {
            (void) context;
            auto *workspace = static_cast<editor_workspace *>(handler->UserData);
            workspace->mSavedOpenStates.clear();
            workspace->mLayouts->active.clear();
        }

        static void *read_open(ImGuiContext *context, ImGuiSettingsHandler *handler, const char *name) {
            (void) context;
            if (std::strcmp(name, "Preset") == 0) {
                return &static_cast<editor_workspace *>(handler->UserData)->mLayouts->active;
            }
            if (std::strcmp(name, SETTINGS_ENTRY) != 0) {
                return nullptr;
            }
            return handler->UserData;
        }

        static void read_line(ImGuiContext *context, ImGuiSettingsHandler *handler, void *entry, const char *line) {
            (void) context;
            auto *workspace = static_cast<editor_workspace *>(handler->UserData);
            const std::string_view text = line;
            auto &active = workspace->mLayouts->active;
            if (entry == &active) {
                if (text.starts_with("Id=")) {
                    const auto id = text.substr(3);
                    if (id == "custom" || core::uuid::parse(id)) {
                        active = id;
                    }
                }
                return;
            }
            // The last '=': a module panel's title may hold one.
            const usize equals = text.rfind('=');
            if (equals == std::string_view::npos || equals == 0) {
                return;
            }
            const std::string_view name = text.substr(0, equals);
            const bool open = text.substr(equals + 1) == "1";
            for (std::pair<std::string, bool> &saved : workspace->mSavedOpenStates) {
                if (saved.first == name) {
                    saved.second = open;
                    return;
                }
            }
            workspace->mSavedOpenStates.emplace_back(std::string(name), open);
        }

        static void apply_all(ImGuiContext *context, ImGuiSettingsHandler *handler) {
            (void) context;
            static_cast<editor_workspace *>(handler->UserData)->apply_saved_open_states();
        }

        static void write_all(ImGuiContext *context, ImGuiSettingsHandler *handler, ImGuiTextBuffer *buffer) {
            (void) context;
            editor_workspace *workspace = static_cast<editor_workspace *>(handler->UserData);
            buffer->appendf("[%s][%s]\n", SETTINGS_TYPE, SETTINGS_ENTRY);
            for (const panel_descriptor &descriptor : workspace->mPanels.descriptors()) {
                if (descriptor.window) {
                    continue;
                }
                const editor_panel *panel = workspace->find_panel(descriptor.name);
                const bool open = panel != nullptr && panel->is_open();
                buffer->appendf("%s=%d\n", descriptor.name.c_str(), open ? 1 : 0);
            }
            // The panels of modules that are not loaded now keep their state: the one they had when their module left,
            // or what the file said about them.
            for (const std::pair<std::string, bool> &saved : workspace->mSavedOpenStates) {
                if (workspace->mPanels.find(saved.first) == nullptr) {
                    buffer->appendf("%s=%d\n", saved.first.c_str(), saved.second ? 1 : 0);
                }
            }
            buffer->append("\n");
            if (!workspace->mLayouts->active.empty()) {
                buffer->appendf("[%s][Preset]\nId=%s\n\n", SETTINGS_TYPE, workspace->mLayouts->active.c_str());
            }
        }

        static void context_shutdown(ImGuiContext *context, ImGuiContextHook *hook) {
            (void) context;
            // The context dies with its handlers and hooks: nothing is left to unregister.
            editor_workspace *workspace = static_cast<editor_workspace *>(hook->UserData);
            workspace->mSettingsContext = nullptr;
            workspace->mSettingsHook = 0;
        }
    };

    /*===========================================================================*/
    /*===========================================================================*/
    // Public methods

    u32 editor_workspace::dockspace_id() noexcept {
        // A fixed hash, not ImGui::GetID(): the id must be the same inside and outside a window's id stack, at load
        // time, at build time and when the dockspace is submitted.
        return static_cast<u32>(ImHashStr(DOCKSPACE_NAME));
    }

    void editor_workspace::set_layout_file(std::string path) {
        mLayoutFile = std::move(path);
        mSavedLayout.clear();
        mLayoutLoaded = false;
    }

    core::result<void> editor_workspace::load_layout(editor_context &context) {
        if (ImGui::GetCurrentContext() == nullptr) {
            return core::make_error(core::error_code::INVALID_STATE, "the layout needs an ImGui context");
        }
        ensure_settings_handler();
        mLayoutLoaded = true;
        mPlayReturn = {};
        mRevealGame = false;
        mLayouts->active.clear();
        if (!context.user_config_directory().empty()) {
            const auto loaded = mLayouts->library.load(context.user_config_directory());
            if (!loaded) {
                CONJURE_LOG_WARN(LOG_EDITOR, "Cannot load layouts.json: {}", loaded.get_error().message());
            }
        }
        mSavedLayout.clear();
        if (!mLayoutFile.empty() && context.has_project()) {
            core::result<std::string> text = context.filesystem().read_text_file(mLayoutFile);
            if (text.has_value()) {
                ImGui::LoadIniSettingsFromMemory(text.value().data(), text.value().size());
                mSavedLayout = std::move(text).value();
            } else if (text.get_error().generic_code() != core::error_code::NOT_FOUND) {
                CONJURE_LOG_WARN(
                  LOG_EDITOR, "{}",
                  support::failure_text(
                    std::format("The layout file '{}' could not be read.", mLayoutFile),
                    text.get_error().message(),
                    "The default layout is in use."
                  )
                );
            }
        }
        // No file, or a file without the dockspace's node (another editor's, an older one): the default layout.
        mDefaultLayoutPending = ImGui::DockBuilderGetNode(static_cast<ImGuiID>(dockspace_id())) == nullptr;
        if (mDefaultLayoutPending) {
            mLayouts->active.clear();
        }
        return core::result<void>::success();
    }

    core::result<void> editor_workspace::save_layout(editor_context &context) {
        if (mLayoutFile.empty() || !context.has_project()) {
            // Nowhere to keep it: the request ImGui made is answered all the same, or it would stand every frame.
            if (ImGui::GetCurrentContext() != nullptr) {
                ImGui::GetIO().WantSaveIniSettings = false;
            }
            return core::result<void>::success();
        }
        if (ImGui::GetCurrentContext() == nullptr) {
            return core::make_error(core::error_code::INVALID_STATE, "the layout needs an ImGui context");
        }
        if (mDefaultLayoutPending) {
            // The default waits for a display (3.14). The dockspace node exists already, empty, with the panels
            // floating beside it: a file holding that would make every later session skip the default.
            ImGui::GetIO().WantSaveIniSettings = false;
            return core::result<void>::success();
        }
        ensure_settings_handler();
        usize size = 0;
        const char *text = ImGui::SaveIniSettingsToMemory(&size);
        ImGui::GetIO().WantSaveIniSettings = false;
        const std::string_view layout(text, size);
        if (layout == mSavedLayout) {
            return core::result<void>::success();
        }
        const std::span<const std::byte> bytes(reinterpret_cast<const std::byte *>(layout.data()), layout.size());
        const core::result<void> written = context.filesystem().write_file_atomic(mLayoutFile, bytes);
        if (!written.has_value()) {
            return written;
        }
        mSavedLayout.assign(layout);
        return core::result<void>::success();
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Private methods

    void editor_workspace::save_layout_now(editor_context &context) {
        const core::result<void> saved = save_layout(context);
        if (saved.has_value()) {
            mLayoutSaveFailed = false;
            return;
        }
        // ImGui asks again after the next change: one warning until a save works again, not one per change.
        if (!mLayoutSaveFailed) {
            CONJURE_LOG_WARN(
              LOG_EDITOR, "{}",
              support::failure_text(
                std::format("The layout could not be saved to '{}'.", mLayoutFile),
                saved.get_error().message()
              )
            );
        }
        mLayoutSaveFailed = true;
    }

    layout_snapshot editor_workspace::capture_layout() {
        const auto [origin, extent] = layout_area();
        const f32 width = std::max(extent.x, MIN_WORK_EXTENT);
        const f32 height = std::max(extent.y, MIN_WORK_EXTENT);
        layout_snapshot data = {};
        std::map<ImGuiID, layout_node> leaves = {};
        std::set<ImGuiID> floating = {};
        const auto add_float = [&](ImVec2 pos, ImVec2 size, layout_node tree) {
            data.floating.push_back({
              (pos.x - origin.x) / width, (pos.y - origin.y) / height,
              size.x / width, size.y / height, std::move(tree)
            });
        };
        // Only registered panel names travel between projects. Do not copy the host's ini, window ids or tool data.
        for (const auto &descriptor : mPanels.descriptors()) {
            if (descriptor.window) {
                continue;
            }
            const editor_panel *panel = find_panel(descriptor.name);
            const bool open = panel != nullptr && panel->is_open();
            const ImGuiID id = panel_window_id(descriptor.name);
            const auto *window = ImGui::FindWindowByID(id);
            const auto *saved = ImGui::FindWindowSettingsByID(id);
            const ImGuiID dock = window != nullptr ? window->DockId : saved != nullptr ? saved->DockId : 0;
            ImGuiDockNode *node = dock != 0 ? ImGui::DockBuilderGetNode(dock) : nullptr;
            if (node != nullptr && node->IsLeafNode()) {
                auto &leaf = leaves[dock];
                leaf.tabs.push_back({descriptor.name, open});
                if (open && node->SelectedTabId == ImHashStr("#TAB", 0, id)) {
                    leaf.front = descriptor.name;
                }
                const auto *root = ImGui::DockNodeGetRootNode(node);
                if (root->IsFloatingNode()) {
                    floating.insert(root->ID);
                }
            } else if (window != nullptr && open) {
                add_float(window->Pos, window->Size, {.tabs = {{descriptor.name, true}}});
            }
        }
        const auto capture = [&](auto &&self, const ImGuiDockNode *node) -> layout_node {
            if (node == nullptr) {
                return {};
            }
            if (node->IsLeafNode()) {
                auto &leaf = leaves[node->ID];
                const auto order = [&](const layout_tab &tab) {
                    const ImGuiID id = panel_window_id(tab.name);
                    if (node->TabBar != nullptr) {
                        const auto &tabs = node->TabBar->Tabs;
                        for (int i = 0; i < tabs.Size; ++i) {
                            if (tabs[i].ID == ImHashStr("#TAB", 0, id)) {
                                return i;
                            }
                        }
                    }
                    const auto *window = ImGui::FindWindowByID(id);
                    const auto *saved = ImGui::FindWindowSettingsByID(id);
                    const int index = window != nullptr ? window->DockOrder : saved != nullptr ? saved->DockOrder : -1;
                    return index >= 0 ? index : std::numeric_limits<int>::max();
                };
                std::ranges::stable_sort(leaf.tabs, {}, order);
                return std::move(leaf);
            }
            layout_node split = {};
            split.vertical = node->SplitAxis == ImGuiAxis_Y;
            const auto span = [&](const ImGuiDockNode *child) {
                return split.vertical ? child->Size.y : child->Size.x;
            };
            const f32 first = span(node->ChildNodes[0]);
            const f32 total = first + span(node->ChildNodes[1]);
            split.share = total > 0.0f ? std::clamp(first / total, MIN_REGION_SHARE, 1.0f - MIN_REGION_SHARE) : 0.5f;
            split.children.push_back(self(self, node->ChildNodes[0]));
            split.children.push_back(self(self, node->ChildNodes[1]));
            return split;
        };
        data.dock = capture(capture, ImGui::DockBuilderGetNode(dockspace_id()));
        for (const ImGuiID id : floating) {
            const auto *node = ImGui::DockBuilderGetNode(id);
            add_float(node->Pos, node->Size, capture(capture, node));
        }
        return data;
    }

    bool editor_workspace::use_layout() {
        const auto [origin, extent] = layout_area();
        if (extent.x < MIN_WORK_EXTENT || extent.y < MIN_WORK_EXTENT) {
            return false;
        }
        auto &state = *mLayouts;
        state.action = layout_action::NONE;
        state.fronts.clear();
        mPanelToShow.clear();
        mFrontFrames = 0;
        const auto known = [&](const layout_tab &tab) {
            // A layout kept from before a panel became a window of its own still names it.
            const auto *descriptor = mPanels.find(tab.name);
            return descriptor != nullptr && !descriptor->window;
        };
        const auto usable = [&](auto &&self, const layout_node &node) -> bool {
            return std::ranges::any_of(node.tabs, known) || std::ranges::any_of(node.children, [&](const auto &child) {
                return self(self, child);
            });
        };
        const auto *entry = state.library.find(state.target);
        if (entry == nullptr || (!usable(usable, entry->data.dock) &&
              std::ranges::none_of(entry->data.floating, [&](const auto &box) { return usable(usable, box.tree); }))) {
            state.active.clear();
            reset_open_states();
            mDefaultLayoutPending = true;
            return false;
        }
        mDefaultLayoutPending = false;
        state.active = entry->id;
        for (auto &instance : mInstances) {
            const auto *descriptor = mPanels.find(instance.name);
            if (descriptor == nullptr || !descriptor->window) {
                instance.panel->set_open(false);
            }
        }
        // A panel whose module is not loaded takes its state from the layout as well, for when the module loads. One
        // the layout does not name is closed, as the loaded ones are.
        std::erase_if(mSavedOpenStates, [this](const auto &saved) { return mPanels.find(saved.first) != nullptr; });
        for (auto &saved : mSavedOpenStates) {
            saved.second = false;
        }
        const auto remember = [&](auto &&self, const layout_node &node) -> void {
            for (const auto &tab : node.tabs) {
                // Not one that has become a window of its own: it is loaded, and no layout opens or closes it.
                if (mPanels.find(tab.name) == nullptr) {
                    remember_open_state(tab.name, tab.open);
                }
            }
            for (const auto &child : node.children) {
                self(self, child);
            }
        };
        remember(remember, entry->data.dock);
        for (const auto &box : entry->data.floating) {
            remember(remember, box.tree);
        }
        const auto place = [&](auto &&self, const layout_node &node, ImGuiID dock) -> void {
            if (!node.children.empty()) {
                const auto &first = node.children.front();
                const auto &second = node.children.back();
                if (!usable(usable, first) || !usable(usable, second)) {
                    // A missing module must not leave a blank column beside the remaining panels.
                    self(self, usable(usable, first) ? first : second, dock);
                    return;
                }
                ImGuiID a = 0;
                ImGuiID b = 0;
                const ImGuiDir direction = node.vertical ? ImGuiDir_Up : ImGuiDir_Left;
                ImGui::DockBuilderSplitNode(dock, direction, node.share, &a, &b);
                self(self, first, a);
                self(self, second, b);
                return;
            }
            std::vector<const char *> names = {};
            for (const auto &tab : node.tabs) {
                if (!known(tab)) {
                    continue;
                }
                names.push_back(tab.name.c_str());
                if (tab.open && open_panel(tab.name) && tab.name == node.front) {
                    state.fronts.push_back(tab.name);
                }
            }
            dock_panels(names, dock);
        };
        const ImGuiID dockspace = dockspace_id();
        ImGui::DockBuilderRemoveNode(dockspace);
        ImGui::DockBuilderAddNode(dockspace, ImGuiDockNodeFlags_DockSpace);
        ImGui::DockBuilderSetNodePos(dockspace, origin);
        ImGui::DockBuilderSetNodeSize(dockspace, extent);
        place(place, entry->data.dock, dockspace);
        ImGui::DockBuilderFinish(dockspace);
        for (const auto &box : entry->data.floating) {
            if (!usable(usable, box.tree)) {
                continue;
            }
            const ImGuiID dock = ImGui::DockBuilderAddNode();
            const f32 w = std::clamp(box.w * extent.x, MIN_WORK_EXTENT, extent.x);
            const f32 h = std::clamp(box.h * extent.y, MIN_WORK_EXTENT, extent.y);
            const f32 x = origin.x + std::clamp(box.x * extent.x, 0.0f, extent.x - w);
            const f32 y = origin.y + std::clamp(box.y * extent.y, 0.0f, extent.y - h);
            ImGui::DockBuilderSetNodeSize(dock, ImVec2(w, h));
            ImGui::DockBuilderSetNodePos(dock, ImVec2(x, y));
            place(place, box.tree, dock);
            ImGui::DockBuilderFinish(dock);
        }
        mDefaultTabsFrames = DEFAULT_TABS_FRAMES;
        return true;
    }

    bool editor_workspace::build_default_layout() {
        const auto [workPos, workSize] = layout_area();
        const kit::kit_context *kit = kit::current();
        if (workSize.x < MIN_WORK_EXTENT || workSize.y < MIN_WORK_EXTENT) {
            // No window yet (the engine's 1x1 display): built once the display has a size.
            return false;
        }

        // The pixel sizes of 3.14 (3.16.3's regions: 262, 340 and 236 px, the bottom row split as the mockup's
        // grid) in whole pixels, as the ratios DockBuilderSplitNode takes: each against the space left in the node it
        // splits, less the splitter ImGui keeps between the two halves (the style's DockingSeparatorSize, the kit's
        // 1 px line). They grow with the kit's scale (the font size over 13 px times the UI scale), as the tabs,
        // headers and bars the kit draws in them do; without a kit context, with the font size alone. So at 1600 x
        // 867 the Hierarchy is 262 wide with its splitter at x 262, the Inspector 340 from x 1260, the bottom row 236
        // tall from y 607 and its left node 946 wide.
        const f32 scale = kit != nullptr ? kit->tokens().scale : font_scale();
        const f32 splitter = ImGui::GetStyle().DockingSeparatorSize;
        const f32 tall = workSize.y - splitter;
        const f32 bottom = region_pixels(DEFAULT_BOTTOM_HEIGHT, scale, tall, MIN_REGION_SHARE, MAX_BOTTOM_SHARE);
        const f32 bottomShare = split_ratio(bottom, tall, false);
        const f32 wide = workSize.x - splitter;
        const f32 left = region_pixels(DEFAULT_LEFT_WIDTH, scale, wide, MIN_REGION_SHARE, MAX_SIDE_SHARE);
        const f32 leftShare = split_ratio(left, wide, true);
        const f32 restWide = std::max(wide - left - splitter, 1.0f);
        const f32 right = region_pixels(DEFAULT_RIGHT_WIDTH, scale, restWide, MIN_REGION_SHARE, MAX_SIDE_SHARE);
        const f32 rightShare = split_ratio(right, restWide, false);
        const f32 bottomLeftWide = std::round(wide * DEFAULT_BOTTOM_LEFT_SHARE);
        const f32 bottomLeft = std::clamp(bottomLeftWide, 1.0f, std::max(1.0f, wide - 1.0f));
        const f32 bottomLeftShare = split_ratio(bottomLeft, wide, true);

        const ImGuiID dockspace = static_cast<ImGuiID>(dockspace_id());
        ImGui::DockBuilderRemoveNode(dockspace);
        ImGui::DockBuilderAddNode(dockspace, ImGuiDockNodeFlags_DockSpace);
        ImGui::DockBuilderSetNodePos(dockspace, workPos);
        ImGui::DockBuilderSetNodeSize(dockspace, workSize);

        // The bottom row first, so it spans the whole width; the columns split what is above it. Each split leaves
        // the central node (the Scene's) in the part away from the edge.
        ImGuiID topNode = 0;
        ImGuiID bottomNode = 0;
        ImGui::DockBuilderSplitNode(dockspace, ImGuiDir_Down, bottomShare, &bottomNode, &topNode);
        ImGuiID leftNode = 0;
        ImGuiID restNode = 0;
        ImGui::DockBuilderSplitNode(topNode, ImGuiDir_Left, leftShare, &leftNode, &restNode);
        ImGuiID rightNode = 0;
        ImGuiID centreNode = 0;
        ImGui::DockBuilderSplitNode(restNode, ImGuiDir_Right, rightShare, &rightNode, &centreNode);
        ImGuiID bottomLeftNode = 0;
        ImGuiID bottomRightNode = 0;
        ImGui::DockBuilderSplitNode(bottomNode, ImGuiDir_Left, bottomLeftShare, &bottomLeftNode, &bottomRightNode);

        dock_panels(CENTRE_PANELS, centreNode);
        dock_panels(LEFT_PANELS, leftNode);
        dock_panels(RIGHT_PANELS, rightNode);
        dock_panels(BOTTOM_LEFT_PANELS, bottomLeftNode);
        dock_panels(BOTTOM_RIGHT_PANELS, bottomRightNode);
        ImGui::DockBuilderFinish(dockspace);
        // The nodes name their front tabs (dock_panels), which a node takes only when its tab bar is made with its
        // windows in it: windows that were docked before (Reset layout) join tab bars that select the last tab added,
        // or the focused window's. Brought forward over the next frames, so a reset shows what the first opening does.
        mDefaultTabsFrames = DEFAULT_TABS_FRAMES;
        return true;
    }

    void editor_workspace::settle_default_tabs() {
        if (mDefaultTabsFrames == 0) {
            return;
        }
        --mDefaultTabsFrames;
        const ImGuiContext &context = *ImGui::GetCurrentContext();
        bool settled = true;
        const bool defaults = mLayouts->active.empty();
        const usize count = defaults ? FRONT_PANELS.size() : mLayouts->fronts.size();
        for (usize i = 0; i < count; ++i) {
            const char *name = defaults ? FRONT_PANELS[i] : mLayouts->fronts[i].c_str();
            const editor_panel *panel = find_panel(name);
            if (panel == nullptr || !panel->is_open()) {
                // Closed (or not made): its region shows whatever is open there.
                continue;
            }
            ImGuiWindow *window = ImGui::FindWindowByID(panel_window_id(name));
            ImGuiTabBar *bar = window != nullptr && window->DockNode != nullptr ? window->DockNode->TabBar : nullptr;
            if (bar == nullptr || ImGui::TabBarFindTabByID(bar, window->TabId) == nullptr) {
                // Not docked in its node's bar yet: it joins as it next begins.
                settled = false;
                continue;
            }
            // A node selects the focused window's tab every frame: where the focus is on another window of this node,
            // it moves to the front tab's window (as a click on the tab moves it), so the reset shows what it asks for;
            // elsewhere the tab is selected and the focus stays where it is.
            const ImGuiWindow *focused = context.NavWindow != nullptr ? context.NavWindow->RootWindow : nullptr;
            const bool focusedHere = focused != nullptr && focused->DockNode == window->DockNode;
            const bool shown = bar->SelectedTabId == window->TabId && bar->VisibleTabId == window->TabId;
            if (shown && (!focusedHere || focused == window)) {
                continue;
            }
            settled = false;
            bar->SelectedTabId = window->TabId;
            if (focusedHere && focused != window) {
                ImGui::FocusWindow(window);
            }
        }
        if (settled) {
            mDefaultTabsFrames = 0;
        }
    }

    void editor_workspace::update_play_tabs(bool playing, bool showOnPlay, bool layoutChanged) {
        // Reopening Game can create its tab at the start of this frame.
        if (mFrontFrames > 0 && !layoutChanged) {
            remember_game_tab();
        }
        // A popup can belong to Game itself. Hiding its tab would discard the open editor and its draft.
        // While waiting, a layout change or a manual switch can still cancel the return.
        if (mInPlay && !playing && !layoutChanged && mPlayReturn.gameNode != 0 && kit::any_popup_open() &&
          check_play_tabs(false)) {
            return;
        }
        if (mInPlay && (layoutChanged || !check_play_tabs(!playing) || !playing)) {
            // A pending reveal must not fight the user's next tab, even in the first frame after Play.
            if (mPanelToFront == "game" && !mPlayReturn.fronts.empty()) {
                mFrontFrames = 0;
            }
            mPlayReturn = {};
            mRevealGame = false;
        }
        if (playing && !mInPlay && showOnPlay && mPanelToShow.empty()) {
            mRevealGame = true;
            // A closed Game may have to dock first. Only its eventual group's earlier tab matters.
            for (const auto &entry : mInstances) {
                if (!entry.panel->is_open()) {
                    continue;
                }
                const auto *window = ImGui::FindWindowByID(entry.panel->chrome().window_id());
                const auto *node = window != nullptr ? window->DockNode : nullptr;
                if (node != nullptr && node->VisibleWindow == window) {
                    mPlayReturn.fronts.push_back({node->ID, window->TabId});
                }
            }
        }
        mInPlay = playing;
        if (mRevealGame && (!showOnPlay || !mPanelToShow.empty())) {
            mRevealGame = false;
            mPlayReturn = {};
        }
        if (mRevealGame && can_reveal_game()) {
            const auto *focus = ImGui::GetCurrentContext()->NavWindow;
            mPlayReturn.focus = focus != nullptr ? focus->RootWindow->ID : 0;
            (void) bring_forward("game");
            mRevealGame = false;
        }
    }

    void editor_workspace::remember_game_tab() {
        // A closed Game rejoins its group only when its window begins. Match against the earlier front
        // then, before settle_front_panel selects Game. A loose window has no other tab to return to.
        auto &state = mPlayReturn;
        if (mPanelToFront != "game" || mRevealGame || state.fronts.empty() || state.gameNode != 0) {
            return;
        }
        auto *game = ImGui::FindWindowByID(panel_window_id("game"));
        auto *node = game != nullptr ? game->DockNode : nullptr;
        if (node == nullptr || node->TabBar == nullptr) {
            return;
        }
        auto *bar = node->TabBar;
        const auto front = std::ranges::find(state.fronts, node->ID, &play_front::node);
        if (front == state.fronts.end() || front->tab == game->TabId) {
            state = {};
            return;
        }
        auto *before = ImGui::TabBarFindTabByID(bar, front->tab);
        auto *now = ImGui::TabBarFindTabByID(bar, game->TabId);
        if (before != nullptr && now != nullptr) {
            state.gameNode = node->ID;
            state.gameTab = now->ID;
            state.gameOrder = ImGui::TabBarGetTabOrder(bar, now);
            state.previousOrder = ImGui::TabBarGetTabOrder(bar, before);
            const auto *root = ImGui::DockNodeGetRootNode(node);
            state.root = root->ID;
            state.floatingPosition = {root->Pos.x, root->Pos.y};
        }
    }

    bool editor_workspace::check_play_tabs(bool stopping) {
        const auto &state = mPlayReturn;
        const auto *moving = ImGui::IsMouseDragging(ImGuiMouseButton_Left)
          ? ImGui::GetCurrentContext()->MovingWindow : nullptr;
        ImGuiWindow *previous = nullptr;
        for (const auto &front : state.fronts) {
            if (front.node != state.gameNode) {
                continue;
            }
            auto *node = ImGui::DockBuilderGetNode(front.node);
            auto *bar = node != nullptr ? node->TabBar : nullptr;
            const u32 expected = state.gameTab;
            if (node == nullptr || node->VisibleWindow == nullptr || node->VisibleWindow->TabId != expected ||
              (bar != nullptr && bar->NextSelectedTabId != 0 && bar->NextSelectedTabId != expected)) {
                return false;
            }
            auto *game = bar != nullptr ? ImGui::TabBarFindTabByID(bar, state.gameTab) : nullptr;
            auto *before = bar != nullptr ? ImGui::TabBarFindTabByID(bar, front.tab) : nullptr;
            const auto *root = ImGui::DockNodeGetRootNode(node);
            const bool movingGroup = moving != nullptr && moving == root->HostWindow;
            if (game == nullptr || before == nullptr || before->Window == nullptr ||
              before->Window->DockNode != node ||
              bar->ReorderRequestTabId == front.tab || bar->ReorderRequestTabId == state.gameTab ||
              movingGroup || moving == before->Window || moving == game->Window ||
              ImGui::TabBarGetTabOrder(bar, game) != state.gameOrder ||
              ImGui::TabBarGetTabOrder(bar, before) != state.previousOrder ||
              root->ID != state.root || (root->IsFloatingNode() &&
              math::vec2(root->Pos.x, root->Pos.y) != state.floatingPosition)) {
                return false;
            }
            previous = before->Window;
            break;
        }
        if (stopping && previous != nullptr) {
            // Keep an edit in another group live. Otherwise give the old tab its keyboard focus back,
            // including when the Stop button itself just took it.
            previous->DockNode->TabBar->SelectedTabId = previous->TabId;
            const auto *nav = ImGui::GetCurrentContext()->NavWindow;
            const auto *focused = nav != nullptr ? nav->RootWindow : nullptr;
            if ((focused != nullptr && focused->DockNode == previous->DockNode) ||
              (state.focus == previous->ID && !kit::any_popup_open() && !kit::text_input_active() &&
              (focused == nullptr || focused->DockNode == nullptr))) {
                ImGui::FocusWindow(previous, ImGuiFocusRequestFlags_RestoreFocusedChild);
            }
        }
        return true;
    }

    bool editor_workspace::can_reveal_game() {
        // Closing a popup restores its previous tab. Wait for that, and never raise a floating
        // Game above a dialog while its buttons still need the pointer.
        if (kit::any_popup_open()) {
            return false;
        }
        if (!kit::text_input_active()) {
            return true;
        }
        // A newly appearing window takes focus before settle_front_panel can restore it. Also defer
        // a tab switch that would hide the active field. Other nodes can switch immediately.
        const editor_panel *panel = find_panel("game");
        const ImGuiWindow *game = ImGui::FindWindowByID(panel_window_id("game"));
        const ImGuiWindow *focused = ImGui::GetCurrentContext()->NavWindow;
        return panel != nullptr && panel->is_open() && game != nullptr && game->WasActive &&
          (game->DockNode == nullptr || focused == nullptr || focused->RootWindow->DockNode != game->DockNode);
    }

    bool editor_workspace::bring_forward(std::string_view name) {
        const editor_panel *existing = find_panel(name);
        const bool wasOpen = existing != nullptr && existing->is_open();
        if (!open_panel(name)) {
            return false;
        }
        // A restore still owed for this panel (it opened a frame or two ago and has taken, or is about to take, the
        // focus) is kept: the window focused now may be this panel itself, never the one to give the focus back to.
        const bool restorePending = mFrontFrames > 0 && mFrontFocus != 0 && mPanelToFront == name;
        mPanelToFront.assign(name);
        mFrontFrames = FRONT_FRAMES;
        if (restorePending) {
            return true;
        }
        // A window ImGui begins again takes the focus as it appears: the window focused now gets it back then.
        const ImGuiContext *imgui = ImGui::GetCurrentContext();
        const bool focused = imgui != nullptr && imgui->NavWindow != nullptr;
        mFrontFocus = !wasOpen && focused ? static_cast<u32>(imgui->NavWindow->RootWindow->ID) : 0;
        return true;
    }

    void editor_workspace::settle_front_panel() {
        if (mFrontFrames == 0) {
            return;
        }
        --mFrontFrames;
        const editor_panel *panel = find_panel(mPanelToFront);
        if (panel == nullptr || !panel->is_open()) {
            // Closed again (or gone) before it came forward: nothing to show.
            mFrontFrames = 0;
            return;
        }
        ImGuiWindow *window = ImGui::FindWindowByID(panel_window_id(mPanelToFront));
        if (window == nullptr || window->LastFrameActive != ImGui::GetFrameCount()) {
            // Opened by the request: its window begins in the next frame.
            return;
        }
        ImGuiDockNode *node = window->DockNode;
        if (mFrontFocus != 0) {
            // It began again and took the focus as it appeared: the focus goes back where it was, unless that window
            // shares its node (where the focused window's tab is the one shown).
            ImGuiWindow *before = ImGui::FindWindowByID(static_cast<ImGuiID>(mFrontFocus));
            const ImGuiWindow *now = ImGui::GetCurrentContext()->NavWindow;
            mFrontFocus = 0;
            const bool taken = now != nullptr && now->RootWindow == window;
            if (taken && before != nullptr && before != window && before->WasActive &&
              (node == nullptr || before->DockNode != node)) {
                ImGui::FocusWindow(before);
            }
        }
        const ImGuiDockNode *root = node != nullptr ? ImGui::DockNodeGetRootNode(node) : nullptr;
        if (root == nullptr || root->IsFloatingNode()) {
            // Loose, or in a floating node: in front of the other windows but never over an open dialog, the focus
            // left where it is (its tab, if it has one, is selected below).
            if (ImGuiWindow *modal = ImGui::FindBlockingModal(window); modal != nullptr) {
                ImGui::BringWindowToDisplayBehind(window->RootWindowDockTree, modal);
            } else {
                ImGui::BringWindowToDisplayFront(window->RootWindowDockTree);
            }
        }
        if (node == nullptr) {
            if (mPanelToFront == "game") {
                mPlayReturn = {};
            }
            mFrontFrames = 0;
            return;
        }
        ImGuiTabBar *bar = node->TabBar;
        if (bar == nullptr || ImGui::TabBarFindTabByID(bar, window->TabId) == nullptr) {
            // Not in its node's bar yet: it joins as it next begins.
            return;
        }
        remember_game_tab();
        // As settle_default_tabs: a node selects the focused window's tab every frame, so where the focus is on
        // another window of this node it moves with the tab (as a click on the tab moves it); elsewhere the tab is
        // selected and the focus stays where it is (the Inspector keeps the keyboard while a pin is made).
        const ImGuiContext &context = *ImGui::GetCurrentContext();
        const ImGuiWindow *focused = context.NavWindow != nullptr ? context.NavWindow->RootWindow : nullptr;
        const bool focusedHere = focused != nullptr && focused->DockNode == node;
        const bool shown = bar->SelectedTabId == window->TabId && bar->VisibleTabId == window->TabId;
        if (shown && (!focusedHere || focused == window)) {
            mFrontFrames = 0;
            return;
        }
        bar->SelectedTabId = window->TabId;
        if (focusedHere && focused != window) {
            ImGui::FocusWindow(window);
        }
    }

    void editor_workspace::reset_open_states() {
        mSavedOpenStates.clear();
        for (const panel_descriptor &descriptor : mPanels.descriptors()) {
            if (descriptor.window) {
                continue;
            }
            if (descriptor.openByDefault) {
                (void) open_panel(descriptor.name);
            } else if (editor_panel *panel = find_panel(descriptor.name); panel != nullptr) {
                panel->set_open(false);
            }
        }
    }

    void editor_workspace::apply_saved_open_states() {
        for (const std::pair<std::string, bool> &saved : mSavedOpenStates) {
            const panel_descriptor *descriptor = mPanels.find(saved.first);
            if (descriptor == nullptr || descriptor->window) {
                // A module panel whose module is not loaded (yet): sync_module_panels reads it when the module loads.
                // Or a panel that had a tab when the file was written and is a window of its own now.
                continue;
            }
            if (saved.second) {
                (void) open_panel(saved.first);
            } else if (editor_panel *panel = find_panel(saved.first); panel != nullptr) {
                panel->set_open(false);
            }
        }
        // What the file says is the state on disk: no save is due for it.
        for (panel_instance &entry : mInstances) {
            entry.lastOpen = entry.panel->is_open();
        }
    }

    void editor_workspace::draw_panel(editor_context &context, panel_instance &entry) {
        const panel_descriptor *descriptor = mPanels.find(entry.name);
        const bool docks = descriptor == nullptr || !descriptor->window;
        if (docks && entry.panel->is_open() && !mDefaultLayoutPending) {
            dock_new_panel(*this, entry.name);
        }
        // The window show_panel() asked for takes the focus as it begins, which selects its tab in its node; a hidden
        // panel begins no window, so the request waits for one that does.
        if (!mPanelToShow.empty() && entry.name == mPanelToShow && entry.panel->is_open()) {
            focus_next_window();
            mPanelToShow.clear();
        }
        // Asked before the panel draws: it may open another one, which moves the list 'entry' is in.
        if (mPrefabScreen && entry.name != "assets" && entry.name != "console" &&
          !entry.name.starts_with(asset_properties_panel::PICTURE_PREFIX)) {
            if (!entry.panel->is_open()) {
                return;
            }
            kit::panel_shell shell(entry.panel->mChrome);
            shell.set_icon(entry.panel->icon());
            shell.set_flush(true);
            shell.set_scrollable(entry.name != "viewport");
            if (shell.begin()) {
                mPrefabScreen->draw(context, entry.name, shell);
            }
            if (shell.close_requested()) {
                entry.panel->set_open(false);
            }
            return;
        }

        auto *preferences = entry.name == preferences_panel::REGISTRY_NAME ?
          dynamic_cast<preferences_panel *>(entry.panel.get()) : nullptr;
        if (entry.name.starts_with(asset_properties_panel::PICTURE_PREFIX) && entry.panel->is_open()) {
            auto &panel = *entry.panel;
            const auto *properties = dynamic_cast<const asset_properties_panel *>(&panel);
            const auto *database = context.asset_database();
            const auto path = properties && database ? database->asset_path_of(properties->shown()) : std::nullopt;
            if (path) {
                auto name = std::string_view(*path).substr(path->rfind('/') + 1);
                if (const auto dot = name.rfind('.'); dot != 0 && dot != name.npos) {
                    name = name.substr(0, dot);
                }
                if (name != panel.title()) {
                    panel.mChrome.set_identity(name, entry.name);
                }
            }
            panel.draw(context);
            const auto *window = ImGui::FindWindowByID(panel.chrome().window_id());
            if (path && window && window->DockNode && window->DockNode->HostWindow &&
              ImGui::GetCurrentContext()->HoveredWindow == window->DockNode->HostWindow &&
              window->DC.DockTabItemRect.Contains(ImGui::GetMousePos()) && !kit::any_popup_open()) {
                kit::show_tooltip(*path);
            }
            return;
        }
        entry.panel->draw(context);
        if (preferences != nullptr && preferences->take_themes_request()) {
            (void) show_panel(theme_editor_panel::REGISTRY_NAME);
        }
    }

    void editor_workspace::submit_dockspace(bool keepAlive) const {
        // The dockspace lays out and submits the docked nodes' tab bars: in the dock chrome's font and metrics.
        const kit::dockspace_scope chrome{};
        ImGui::DockSpaceOverViewport(
          static_cast<ImGuiID>(dockspace_id()),
          ImGui::GetMainViewport(),
          keepAlive ? ImGuiDockNodeFlags_KeepAliveOnly : ImGuiDockNodeFlags_PassthruCentralNode
        );
    }

    bool editor_workspace::layout_save_due() noexcept {
        // After io.IniSavingRate seconds of a changed layout, so a dragged splitter is written once, not every frame.
        return ImGui::GetIO().WantSaveIniSettings;
    }

    void editor_workspace::focus_next_window() noexcept {
        ImGui::SetNextWindowFocus();
    }

    u64 editor_workspace::imgui_frame() noexcept {
        return static_cast<u64>(ImGui::GetFrameCount());
    }

    void editor_workspace::mark_layout_changed() noexcept {
        ImGui::MarkIniSettingsDirty();
    }

    void editor_workspace::ensure_settings_handler() {
        ImGuiContext *current = ImGui::GetCurrentContext();
        if (current == nullptr) {
            return;
        }
        const ImGuiSettingsHandler *existing = ImGui::FindSettingsHandler(SETTINGS_TYPE);
        if (current == mSettingsContext && existing != nullptr && existing->UserData == this) {
            return;
        }
        // A context of an earlier attach (a test that reuses the workspace) lets go of it first.
        release_settings_handler();
        if (existing != nullptr) {
            // Another workspace on the same context (tests draw two in one): the last one to load or save owns it.
            ImGui::RemoveSettingsHandler(SETTINGS_TYPE);
        }
        ImGuiSettingsHandler handler = {};
        handler.TypeName = SETTINGS_TYPE;
        handler.TypeHash = ImHashStr(SETTINGS_TYPE);
        handler.ClearAllFn = &workspace_settings_bridge::clear;
        handler.ReadInitFn = &workspace_settings_bridge::clear;
        handler.ReadOpenFn = &workspace_settings_bridge::read_open;
        handler.ReadLineFn = &workspace_settings_bridge::read_line;
        handler.ApplyAllFn = &workspace_settings_bridge::apply_all;
        handler.WriteAllFn = &workspace_settings_bridge::write_all;
        handler.UserData = this;
        ImGui::AddSettingsHandler(&handler);
        // The workspace may outlive the context (a test's frame scope ends first): the hook says when it is gone.
        ImGuiContextHook hook = {};
        hook.Type = ImGuiContextHookType_Shutdown;
        hook.Callback = &workspace_settings_bridge::context_shutdown;
        hook.UserData = this;
        mSettingsHook = ImGui::AddContextHook(current, &hook);
        mSettingsContext = current;
    }

    void editor_workspace::release_settings_handler() noexcept {
        if (mSettingsContext == nullptr) {
            return;
        }
        ImGuiContext *previous = ImGui::GetCurrentContext();
        ImGuiContext *settings = static_cast<ImGuiContext *>(mSettingsContext);
        ImGui::SetCurrentContext(settings);
        const ImGuiSettingsHandler *handler = ImGui::FindSettingsHandler(SETTINGS_TYPE);
        if (handler != nullptr && handler->UserData == this) {
            ImGui::RemoveSettingsHandler(SETTINGS_TYPE);
        }
        ImGui::RemoveContextHook(settings, mSettingsHook);
        ImGui::SetCurrentContext(previous);
        mSettingsContext = nullptr;
        mSettingsHook = 0;
    }
}
