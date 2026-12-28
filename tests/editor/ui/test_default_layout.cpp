#include "conjure/testing/doctest.h"

#include "editor_test_support.h"

#include "conjure/testing/log_category.h"
#include "conjure/testing/test_environment.h"

#include "editor/kit/typography.h"
#include "editor/kit/view_frame.h"
#include "kit/golden/grid_sweeper_layout.h"
#include "kit/support/kit_test_support.h"
#include "kit/text/bundled_font_support.h"
#include "ui/draw_test_support.h"
#include "ui/module_test_support.h"

#include "conjure/core/json/document.h"
#include "conjure/core/log.h"
#include "conjure/editor/kit/containers.h"
#include "conjure/editor/kit/kit_context.h"
#include "conjure/editor/kit/popups.h"
#include "conjure/editor/kit/record.h"
#include "conjure/editor/kit/tokens.h"
#include "conjure/editor/play_controller.h"
#include "conjure/editor/play_edit_log.h"
#include "conjure/editor/theme.h"
#include "conjure/editor/theme_library.h"
#include "conjure/editor/user_settings.h"
#include "conjure/modules/module_manager.h"
#include "conjure/editor/ui/editor_workspace.h"
#include "conjure/editor/ui/imgui_frame_scope.h"
#include "conjure/editor/ui/panels/ai_session_panel.h"
#include "conjure/editor/ui/panels/console_panel.h"
#include "conjure/editor/ui/panels/history_panel.h"
#include "conjure/editor/ui/panels/inspector_panel.h"
#include "conjure/editor/ui/panels/persist_panel.h"
#include "conjure/editor/ui/panels/profiler_panel.h"
#include "conjure/editor/ui/panels/project_settings_panel.h"
#include "conjure/editor/ui/panels/theme_editor_panel.h"
#include "conjure/editor/ui/panels/toolbar_panel.h"
#include "conjure/editor/ui/panels/widget_gallery_panel.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <array>
#include <cfloat>
#include <cmath>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

// The default layout as a whole (docs/design/04b_editor_widget_kit.md 3.16.10 items 3 and 5): the Grid Sweeper scene
// the mockup shows (Cell (19) selected, play paused, four pins) in the editor's 1600 x 867 client area, with every
// panel migrated in phases 1 to 4a in front of its node in turn, swept for stock ink in every built-in theme at 100 and
// 150 % with the data the phase 4a gaps filled shown, and compared structurally, in the six golden themes, with the
// references captured from the owner-approved editor in tests/editor/data/kit_layout (editor UX round 2, section 0: no
// longer the hand-written ones of 3.16.3).

using namespace conjure;
using namespace conjure::editor;
using namespace conjure::editor::ui;

namespace {
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    /// <summary>
    /// A built-in theme and the name its reference file takes (layout_<file>.json). Only the scripting cases use them.
    /// </summary>
    struct theme_file {
        std::string_view name = {};
        std::string_view file = {};
    };

    constexpr std::array<theme_file, 6> THEMES = {{
        {"Midnight", "midnight"},
        {"Autumn", "autumn"},
        {"Deep Ocean", "deep_ocean"},
        {"Aurora", "aurora"},
        {"Synthwave", "synthwave"},
        {"High contrast", "high_contrast"},
    }};
#endif

    // The panels migrated in phase 4a, brought in front of their nodes in turn: Game (the Scene view's node), Project
    // Settings (a window of its own), Assets (the bottom left's) and AI session (the bottom right's), then History (the
    // bottom left's again).
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    constexpr std::array<std::string_view, 4> PHASE_4A_PANELS = {"game", "project_settings", "assets", "ai_session"};
#endif
    constexpr std::string_view HISTORY_PANEL = "history";

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    // The panels migrated in phase 4b, brought in front in turn: the Profiler (a mockup tab, opened by set_up) and the
    // Theme editor in their nodes, then the Widget gallery, which floats and is closed again after its frame.
    constexpr std::string_view PROFILER_PANEL = "profiler";
#endif

    /// <summary>
    /// The editor's client area at 100 % (3.16.3: the mockup's artboard less the operating system's caption).
    /// </summary>
    const math::vec2 DISPLAY(1600.0f, 867.0f);

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    /*-----------------------------------------------------------------------*/
    // The reverse pass

    /// <summary>
    /// The colour the reverse pass gives the stock colour at 'index': red 254, blue 1 and the index as its green, so a
    /// vertex in it names the colour it was drawn in (ImGui scales a colour's alpha, never its red, green and blue).
    /// </summary>
    [[nodiscard]] ImVec4 mark_of(i32 index) noexcept {
        return ImVec4(254.0f / 255.0f, static_cast<f32>(index) / 255.0f, 1.0f / 255.0f, 254.0f / 255.0f);
    }

    /// <summary>
    /// Adds to 'seen' the index of every marked colour (mark_of) that a vertex of the last frame was drawn in: the
    /// draw lists of the windows the frame drew and of the viewports' foreground and background.
    /// </summary>
    void collect_marks(std::set<i32> &seen) {
        const auto scan = [&seen](const ImDrawList *drawList) {
            if (drawList == nullptr) {
                return;
            }
            for (const ImDrawVert &vertex : drawList->VtxBuffer) {
                const u32 red = (vertex.col >> IM_COL32_R_SHIFT) & 0xFFu;
                const u32 green = (vertex.col >> IM_COL32_G_SHIFT) & 0xFFu;
                const u32 blue = (vertex.col >> IM_COL32_B_SHIFT) & 0xFFu;
                const u32 alpha = (vertex.col >> IM_COL32_A_SHIFT) & 0xFFu;
                if (red == 254 && blue == 1 && alpha != 0) {
                    seen.insert(static_cast<i32>(green));
                }
            }
        };
        const ImGuiContext &context = *ImGui::GetCurrentContext();
        for (const ImGuiWindow *window : context.Windows) {
            if (window->WasActive) {
                scan(window->DrawList);
            }
        }
        for (const ImGuiViewportP *viewport : context.Viewports) {
            scan(viewport->BgFgDrawLists[0]);
            scan(viewport->BgFgDrawLists[1]);
        }
    }
#endif

    /*-----------------------------------------------------------------------*/
    // The workspace on the Grid Sweeper fixture (kit_test::build_grid_sweeper and kit_test::grid_sweeper_layout in
    // kit/golden/grid_sweeper_layout.h, shared with the kit's goldens)

    /// <summary>
    /// The default layout with the built-in panels, the mockup's tabs opened as well and the migrated panels in front
    /// of their nodes. Cell (19) was selected before the Hierarchy first drew, so the tree opens scrolled to its row,
    /// which lies below the fold in this fixture (the template "Cell" and the Board's 63 cells come first;
    /// hierarchy_tree_at_top shows the tree's top, the scene's row first, as the mockup draws it).
    /// </summary>
    void set_up(
      editor_test::headless_editor &editor,
      editor_workspace &workspace,
      kit_test::grid_sweeper_layout &session
    ) {
        workspace.set_layout_file(std::string(LAYOUT_FILE));
        workspace.create_default_panels(editor.context());
        session.frames(3);
        for (const std::string_view panel : kit_test::MOCKUP_TABS) {
            REQUIRE(workspace.open_panel(panel));
            session.frames(2);
        }
        for (const std::string_view panel : kit_test::MOCKUP_PANELS) {
            REQUIRE(workspace.show_panel(panel));
            session.frames(2);
        }
        session.away();
    }

    /// <summary>
    /// The window of the panel registered as 'registry' ("###<registry>"), REQUIREd to exist.
    /// </summary>
    [[nodiscard]] ImGuiWindow *registry_window(std::string_view registry) {
        const std::string name = "###" + std::string(registry);
        ImGuiWindow *window = ImGui::FindWindowByName(name.c_str());
        REQUIRE_MESSAGE(window != nullptr, registry);
        return window;
    }

    /// <summary>
    /// The rectangle of the floating dock node a panel's window is in (its root node); REQUIREd to float.
    /// </summary>
    [[nodiscard]] kit::rect floating_node(std::string_view registry) {
        const ImGuiWindow *window = registry_window(registry);
        REQUIRE(window->DockNode != nullptr);
        const ImGuiDockNode *root = ImGui::DockNodeGetRootNode(window->DockNode);
        REQUIRE(root != nullptr);
        REQUIRE(root->IsFloatingNode());
        return kit::rect::at(math::vec2(root->Pos.x, root->Pos.y), math::vec2(root->Size.x, root->Size.y));
    }

    /// <summary>
    /// The index in the last frame's draw data of the draw list a window drew into; -1 when it drew none.
    /// </summary>
    [[nodiscard]] int draw_list_index(const ImGuiWindow &window) {
        const ImDrawData *data = ImGui::GetDrawData();
        REQUIRE(data != nullptr);
        for (int index = 0; index < data->CmdListsCount; ++index) {
            if (data->CmdLists[index] == window.DrawList) {
                return index;
            }
        }
        return -1;
    }

    /// <summary>
    /// The vertices of the last frame's draw lists in exactly 'colour' inside 'area' (edges included), per list index.
    /// </summary>
    [[nodiscard]] std::vector<int> lists_with(const theme_colour &colour, const kit::rect &area) {
        const ImU32 wanted = IM_COL32(colour.r, colour.g, colour.b, colour.a);
        const ImDrawData *data = ImGui::GetDrawData();
        REQUIRE(data != nullptr);
        std::vector<int> found = {};
        for (int index = 0; index < data->CmdListsCount; ++index) {
            for (const ImDrawVert &vertex : data->CmdLists[index]->VtxBuffer) {
                const bool inside = vertex.pos.x >= area.min.x && vertex.pos.x <= area.max.x &&
                  vertex.pos.y >= area.min.y && vertex.pos.y <= area.max.y;
                if (vertex.col == wanted && inside) {
                    found.push_back(index);
                    break;
                }
            }
        }
        return found;
    }

    /// <summary>
    /// The indices of the last frame's draw lists with vertices in exactly 'colour' within 1.5 px of each of the four
    /// corners of 'area': the lists that stroked it (content in that colour near one corner does not count).
    /// </summary>
    [[nodiscard]] std::vector<int> lists_framing(const theme_colour &colour, const kit::rect &area) {
        constexpr f32 REACH = 1.5f;
        const ImU32 wanted = IM_COL32(colour.r, colour.g, colour.b, colour.a);
        const std::array<math::vec2, 4> corners = {
            area.min, math::vec2(area.max.x, area.min.y), math::vec2(area.min.x, area.max.y), area.max,
        };
        const ImDrawData *data = ImGui::GetDrawData();
        REQUIRE(data != nullptr);
        std::vector<int> found = {};
        for (int index = 0; index < data->CmdListsCount; ++index) {
            std::array<bool, 4> reached = {};
            for (const ImDrawVert &vertex : data->CmdLists[index]->VtxBuffer) {
                if (vertex.col != wanted) {
                    continue;
                }
                for (usize corner = 0; corner < corners.size(); ++corner) {
                    const bool touches = std::abs(vertex.pos.x - corners[corner].x) <= REACH &&
                      std::abs(vertex.pos.y - corners[corner].y) <= REACH;
                    reached[corner] = reached[corner] || touches;
                }
            }
            if (reached[0] && reached[1] && reached[2] && reached[3]) {
                found.push_back(index);
            }
        }
        return found;
    }

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    /// <summary>
    /// How many vertices of a window's draw list lie inside 'area' in the colour of a scrollbar grab (any of its three
    /// states, at any opacity).
    /// </summary>
    [[nodiscard]] usize grab_vertices(const ImGuiWindow &window, const kit::rect &area) {
        usize count = 0;
        constexpr std::array<ImGuiCol, 3> GRAB_COLOURS = {
            ImGuiCol_ScrollbarGrab, ImGuiCol_ScrollbarGrabHovered, ImGuiCol_ScrollbarGrabActive,
        };
        for (const ImGuiCol colour : GRAB_COLOURS) {
            const ImU32 rgb = ImGui::GetColorU32(colour) & ~IM_COL32_A_MASK;
            for (const ImDrawVert &vertex : window.DrawList->VtxBuffer) {
                // Strictly inside: a field's edge may lie on the strip's left side.
                const bool inside = vertex.pos.x > area.min.x + 0.5f && vertex.pos.x < area.max.x - 0.5f &&
                  vertex.pos.y >= area.min.y && vertex.pos.y <= area.max.y;
                if ((vertex.col & ~IM_COL32_A_MASK) == rgb && (vertex.col & IM_COL32_A_MASK) != 0 && inside) {
                    ++count;
                }
            }
        }
        return count;
    }

    /// <summary>
    /// The child window of the kit view keyed 'key' that the last frame drew (its CONTAINER record item's); REQUIREd.
    /// </summary>
    [[nodiscard]] ImGuiWindow *view_of(const kit::kit_context &kit, std::string_view key) {
        const kit::frame_record &record = kit.record();
        const kit::record_item *view = nullptr;
        for (const kit::record_item &item : record.items()) {
            if (view == nullptr && item.kind == kit::widget_kind::CONTAINER && record.key_of(item) == key) {
                view = &item;
            }
        }
        REQUIRE_MESSAGE(view != nullptr, key);
        for (ImGuiWindow *window : ImGui::GetCurrentContext()->Windows) {
            if (window->ChildId == view->id && (window->Flags & ImGuiWindowFlags_ChildWindow) != 0) {
                return window;
            }
        }
        FAIL("the view's window is missing");
        return nullptr;
    }

    /// <summary>
    /// Scrolls the Hierarchy's tree back to its top, the scene's row first, as the mockup draws it, over two frames.
    /// </summary>
    void hierarchy_tree_at_top(kit_test::grid_sweeper_layout &session) {
        ImGuiWindow *tree = session.hierarchy_tree();
        REQUIRE(tree != nullptr);
        ImGui::SetScrollY(tree, 0.0f);
        session.frames(2);
    }

    /// <summary>
    /// What a sweep frame drew of the default layout: every migrated panel's own widgets.
    /// </summary>
    void check_panels_drawn(const kit_test::grid_sweeper_layout &session) {
        CHECK(session.count(kit::widget_kind::TREE_ROW) > 10);
        CHECK(session.count(kit::widget_kind::SECTION) >= 3);
        CHECK(session.count(kit::widget_kind::PROPERTY_ROW) >= 3);
        CHECK(session.count(kit::widget_kind::PICTURE) >= 1);
        CHECK(session.count(kit::widget_kind::LOG_ROW) >= 4);
        CHECK(session.count(kit::widget_kind::TABLE_ROW) >= 1);
    }

    /// <summary>
    /// The texts the last frame recorded for the items of a kind, in submission order.
    /// </summary>
    [[nodiscard]] std::vector<std::string> texts_of(const kit::kit_context &kit, kit::widget_kind kind) {
        std::vector<std::string> texts = {};
        const kit::frame_record &record = kit.record();
        for (const kit::record_item &item : record.items()) {
            if (item.kind == kind) {
                texts.emplace_back(record.text_of(item));
            }
        }
        return texts;
    }

    [[nodiscard]] bool any_holds(const std::vector<std::string> &texts, std::string_view part) {
        for (const std::string &text : texts) {
            if (text.find(part) != std::string::npos) {
                return true;
            }
        }
        return false;
    }

    /// <summary>
    /// True when 'text' begins with a local time as the console shows it ("12:02:41.118 ").
    /// </summary>
    [[nodiscard]] bool starts_with_time(std::string_view text) noexcept {
        constexpr std::string_view PATTERN = "00:00:00.000 ";
        if (text.size() < PATTERN.size()) {
            return false;
        }
        for (usize index = 0; index < PATTERN.size(); ++index) {
            const char expected = PATTERN[index];
            const char actual = text[index];
            const bool digit = actual >= '0' && actual <= '9';
            if (expected == '0' ? !digit : actual != expected) {
                return false;
            }
        }
        return true;
    }

    /// <summary>
    /// True when the last frame drew a label holding 'part' inside 'area' (a banner's or a card's spans).
    /// </summary>
    [[nodiscard]] bool label_inside(const kit::kit_context &kit, const kit::rect &area, std::string_view part) {
        const kit::frame_record &record = kit.record();
        for (const kit::record_item &item : record.items()) {
            const kit::rect &bounds = item.bounds;
            const bool inside = bounds.min.x >= area.min.x && bounds.min.y >= area.min.y &&
              bounds.max.x <= area.max.x && bounds.max.y <= area.max.y;
            if (item.kind == kit::widget_kind::LABEL && inside &&
                record.text_of(item).find(part) != std::string_view::npos) {
                return true;
            }
        }
        return false;
    }

    /// <summary>
    /// True when the last frame drew an item of 'kind' inside 'area' (to half a pixel).
    /// </summary>
    [[nodiscard]] bool kind_inside(const kit::kit_context &kit, const kit::rect &area, kit::widget_kind kind) {
        for (const kit::record_item &item : kit.record().items()) {
            const kit::rect &bounds = item.bounds;
            const bool inside = bounds.min.x >= area.min.x - 0.5f && bounds.min.y >= area.min.y - 0.5f &&
              bounds.max.x <= area.max.x + 0.5f && bounds.max.y <= area.max.y + 0.5f;
            if (item.kind == kind && inside) {
                return true;
            }
        }
        return false;
    }

    /// <summary>
    /// What the data gaps of phase 4a (3.16.11) put on the default layout while play is paused with the fixture's
    /// pins: each console line's time first; the Persist table's pinned field before and after its edit (at 100 %:
    /// at 150 % the edit column cuts the runs after the value before) and who changed it, the fixture's commands
    /// coming from a protocol client; the inspector's Layer row (editor UX round 2, item 13a), the prefab banner with
    /// its override count and Revert beside Apply; the Scene view's stats chip with the frames' CPU time (shown only
    /// with Info on, item 8: the sweep turns it on).
    /// </summary>
    void check_new_data(const kit::kit_context &kit, const kit_test::grid_sweeper_layout &session, f32 scale) {
        const std::vector<std::string> lines = texts_of(kit, kit::widget_kind::LOG_ROW);
        REQUIRE_FALSE(lines.empty());
        for (const std::string &line : lines) {
            CAPTURE(line);
            CHECK(starts_with_time(line));
        }
        const std::vector<std::string> pins = texts_of(kit, kit::widget_kind::TABLE_ROW);
        if (scale == 1.0f) {
            // The edit column: before, an arrow, now.
            CHECK(any_holds(pins, " \xE2\x86\x92 "));
        }
        CHECK(any_holds(pins, persist_panel::changed_by_text(edit_origin::CLIENT)));
        // editor UX round 2, item 13a: Layer is a property row of the Entity section (was a "Layer: ..." button), its
        // value a dropdown naming the layer.
        const kit::record_item *layer = session.find(kit::widget_kind::PROPERTY_ROW, inspector_panel::LAYER_KEY);
        REQUIRE(layer != nullptr);
        CHECK(kit.record().text_of(*layer) == "Layer");
        CHECK(kind_inside(kit, layer->bounds, kit::widget_kind::DROPDOWN));
        const kit::record_item *banner = session.find(kit::widget_kind::OVERLAY, "prefab");
        REQUIRE(banner != nullptr);
        CHECK(label_inside(kit, banner->bounds, "1 override"));
        CHECK(session.find(kit::widget_kind::BUTTON, inspector_panel::REVERT_PREFAB_KEY) != nullptr);
        const kit::record_item *stats = session.find(kit::widget_kind::OVERLAY, "stats");
        REQUIRE(stats != nullptr);
        CHECK(label_inside(kit, stats->bounds, "cpu "));
    }

    /*-----------------------------------------------------------------------*/
    // The structural references (editor UX round 2, section 0: captured from the owner-approved editor's frame
    // record into tests/editor/data/kit_layout, version 2; the mockup's hand-measured geometry is gone)

    /// <summary>
    /// Finds the rectangle of a region a reference entry's "within" names that is not an entry matched before;
    /// nullopt when there is none.
    /// </summary>
    using region_lookup = std::function<std::optional<kit::rect>(std::string_view)>;

    /// <summary>
    /// Is handed each reference entry whose selector found an item: the entry's index in the reference's items, the
    /// entry and the item.
    /// </summary>
    using entry_visitor = std::function<void(usize, const core::json::value &, const kit::record_item &)>;

    /// <summary>
    /// The rectangle keys an entry may give, in the order a reference writes them.
    /// </summary>
    constexpr std::array<std::string_view, 6> RECT_KEYS = {"x", "y", "w", "h", "right", "bottom"};

    /// <summary>
    /// The token keys an entry may give: the colour tokens it was filled, edged and written with, and its type role.
    /// </summary>
    constexpr std::array<std::string_view, 4> TOKEN_KEYS = {"fill", "line", "text", "role"};

    /// <summary>
    /// The rectangle the panel window registered as 'registry' ("###<registry>") took in the last frame; nullopt when
    /// there is no such window.
    /// </summary>
    [[nodiscard]] std::optional<kit::rect> panel_window(std::string_view registry) {
        const std::string name = "###" + std::string(registry);
        const ImGuiWindow *window = ImGui::FindWindowByName(name.c_str());
        if (window == nullptr) {
            return std::nullopt;
        }
        return kit::rect::at(math::vec2(window->Pos.x, window->Pos.y), math::vec2(window->Size.x, window->Size.y));
    }

    [[nodiscard]] bool contains(const kit::rect &outer, const kit::rect &inner) noexcept {
        return inner.min.x >= outer.min.x && inner.min.y >= outer.min.y && inner.max.x <= outer.max.x &&
          inner.max.y <= outer.max.y;
    }

    /// <summary>
    /// The record item a reference entry's selector names: its kind and key, optionally the token it was filled or
    /// written with, a region it lies in ("within" an entry matched before, else the panel window 'windows' finds by
    /// that name), and which of the matches ("nth", in the record's order). nullptr when there is none, or when
    /// "within" names neither.
    /// </summary>
    [[nodiscard]] const kit::record_item *select(
      const kit::frame_record &record,
      const core::json::value &selector,
      const std::map<std::string, kit::rect, std::less<>> &matched,
      const region_lookup &windows
    ) {
        const std::string_view kind = selector["kind"].as_string();
        const std::string_view key = selector["key"].as_string();
        if (selector.contains("inside")) {
            // editor UX round 2, section 0: hand-measured regions are gone; an entry still holding one names its
            // panel window with "within" instead, so it finds nothing rather than matching without its region.
            return nullptr;
        }
        std::optional<kit::rect> within = std::nullopt;
        if (selector.contains("within")) {
            const std::string_view region = selector["within"].as_string();
            const auto found = matched.find(region);
            within = found != matched.end() ? std::optional<kit::rect>(found->second) : windows(region);
            if (!within.has_value()) {
                return nullptr;
            }
        }
        const i64 nth = selector["nth"].as_i64(0);
        i64 seen = 0;
        for (const kit::record_item &item : record.items()) {
            if (kit::to_string(item.kind) != kind || record.key_of(item) != key) {
                continue;
            }
            if (selector.contains("fill") && kit::to_string(item.fill) != selector["fill"].as_string()) {
                continue;
            }
            if (selector.contains("text") && kit::to_string(item.text) != selector["text"].as_string()) {
                continue;
            }
            if (within.has_value() && !contains(*within, item.bounds)) {
                continue;
            }
            if (seen == nth) {
                return &item;
            }
            ++seen;
        }
        return nullptr;
    }

    /// <summary>
    /// Matches a reference's entries against a frame record in order, handing each found item to 'visit'; returns
    /// the names of the entries whose selector finds nothing.
    /// </summary>
    [[nodiscard]] std::vector<std::string> match_entries(
      const kit::frame_record &record,
      const core::json::value &reference,
      const region_lookup &windows,
      const entry_visitor &visit
    ) {
        std::vector<std::string> missing = {};
        std::map<std::string, kit::rect, std::less<>> matched = {};
        usize index = 0;
        for (const core::json::value entry : reference["items"]) {
            const std::string_view name = entry["name"].as_string();
            const kit::record_item *found = select(record, entry["select"], matched, windows);
            if (found == nullptr) {
                missing.emplace_back(name);
            } else {
                visit(index, entry, *found);
                matched.emplace(std::string(name), found->bounds);
            }
            ++index;
        }
        return missing;
    }

    /// <summary>
    /// The edge or size of 'bounds' a rectangle key names (RECT_KEYS).
    /// </summary>
    [[nodiscard]] f32 edge_of(const kit::rect &bounds, std::string_view key) {
        if (key == "x") {
            return bounds.min.x;
        }
        if (key == "y") {
            return bounds.min.y;
        }
        if (key == "w") {
            return bounds.width();
        }
        if (key == "h") {
            return bounds.height();
        }
        if (key == "right") {
            return bounds.max.x;
        }
        REQUIRE(key == "bottom");
        return bounds.max.y;
    }

    /// <summary>
    /// The name of the token or type role of 'item' a token key names (TOKEN_KEYS).
    /// </summary>
    [[nodiscard]] std::string_view token_of(const kit::record_item &item, std::string_view key) {
        if (key == "fill") {
            return kit::to_string(item.fill);
        }
        if (key == "line") {
            return kit::to_string(item.line);
        }
        if (key == "text") {
            return kit::to_string(item.text);
        }
        REQUIRE(key == "role");
        return kit::to_string(item.role);
    }

    /// <summary>
    /// Compares a recorded item with its reference entry: each edge or size the entry gives within the file's
    /// tolerance, each token and the type role it gives by name.
    /// </summary>
    void check_entry(const kit::record_item &item, const core::json::value &entry, f32 tolerance) {
        const core::json::value rect = entry["rect"];
        for (const std::string_view edge : RECT_KEYS) {
            if (rect.contains(edge)) {
                const f32 actual = edge_of(item.bounds, edge);
                CAPTURE(edge);
                CAPTURE(actual);
                CHECK(std::abs(actual - rect[edge].as_f32()) <= tolerance);
            }
        }
        const core::json::value tokens = entry["tokens"];
        for (const std::string_view token : TOKEN_KEYS) {
            if (tokens.contains(token)) {
                CAPTURE(token);
                CHECK(token_of(item, token) == tokens[token].as_string());
            }
        }
    }

    /// <summary>
    /// The capture mode (section 0): rewrites in 'reference' only the rect keys (RECT_KEYS) and token keys
    /// (TOKEN_KEYS) each entry already has, from the item its selector finds in 'record'; names, selectors, notes and
    /// every other member stay as they are, and no key is added. Returns the names of the entries whose selector
    /// finds nothing, left unchanged: a person edits or removes such an entry, citing its spec item.
    /// </summary>
    [[nodiscard]] std::vector<std::string> capture_reference(
      core::json::document &reference,
      const kit::frame_record &record,
      const region_lookup &windows
    ) {
        // Read from a copy: the pointers write into 'reference' while its entries are walked.
        const core::json::document source = reference;
        const auto rewrite = [&](usize index, const core::json::value &entry, const kit::record_item &item) {
            const core::json::value rect = entry["rect"];
            for (const std::string_view edge : RECT_KEYS) {
                if (!rect.contains(edge)) {
                    continue;
                }
                // Whole pixels stay integers, as a person writes them.
                const f32 actual = edge_of(item.bounds, edge);
                const std::string pointer = std::format("/items/{}/rect/{}", index, edge);
                const bool whole = std::round(actual) == actual;
                const bool written = whole ? reference.set_pointer(pointer, static_cast<i64>(actual))
                                           : reference.set_pointer(pointer, actual);
                REQUIRE_MESSAGE(written, pointer);
            }
            const core::json::value tokens = entry["tokens"];
            for (const std::string_view token : TOKEN_KEYS) {
                if (tokens.contains(token)) {
                    const std::string pointer = std::format("/items/{}/tokens/{}", index, token);
                    REQUIRE_MESSAGE(reference.set_pointer(pointer, token_of(item, token)), pointer);
                }
            }
        };
        return match_entries(record, source.root(), windows, rewrite);
    }

    /// <summary>
    /// Writes a captured reference over its file as 4-space pretty JSON with a final newline, and logs one WARN
    /// naming the file.
    /// </summary>
    void write_reference(const core::json::document &reference, const std::filesystem::path &file) {
        const std::string text = reference.to_string(true);
        REQUIRE_FALSE(text.empty());
        std::ofstream output(file, std::ios::binary | std::ios::trunc);
        REQUIRE(output.is_open());
        output << text << '\n';
        output.close();
        REQUIRE_FALSE(output.fail());
        CONJURE_LOG_WARN(
          testing::LOG_TESTING,
          "structural reference {} rewritten from the frame record (--conjure-update-golden)",
          file.generic_string()
        );
    }

    [[nodiscard]] std::filesystem::path reference_file(std::string_view file) {
        return editor_test::fixture_directory().parent_path() / "kit_layout" / std::format("layout_{}.json", file);
    }
#endif
}

TEST_SUITE("editor/ui/default_layout") {

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    TEST_CASE("default_layout - the migrated panels in every built-in theme at 100 and 150 %: no canary ink, no stock "
      "item [kit_conformance]") {
        // 3.16.7 item 5 for the whole default layout: the hierarchy with pins, changes and a dimmed row, the inspector
        // with several components and a prefab instance, the Scene view playing and paused, Persist with pins (one
        // skipped at Stop) and its last stop's report, the console with a line of every level, the Persist panel row's
        // reveal, and every other panel in front in turn: Game, Project Settings, Assets, AI session, History, the
        // Profiler, the Theme editor and the Widget gallery.
        const std::filesystem::path fonts = editor_test::bundled_font_folder();
        editor_test::headless_editor_options options = {};
        options.projectName = "grid_sweeper";
        editor_test::headless_editor editor(options);
        const kit_test::grid_sweeper sweeper = kit_test::build_grid_sweeper(editor);
        imgui_frame_scope scope(DISPLAY);
        ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        kit::kit_context kit;
        const kit::current_kit_scope current(kit);
        kit.set_canary_enabled(true);
        editor_workspace workspace;
        kit_test::grid_sweeper_layout session(editor, workspace, scope, kit, fonts);
        session.show("Midnight", 1.0f);
        set_up(editor, workspace, session);
        REQUIRE(editor.context().selection().primary().to_string() == sweeper.cell19);
        console_panel *console = dynamic_cast<console_panel *>(workspace.find_panel("console"));
        REQUIRE(console != nullptr);
        console->set_min_level(core::log_level::TRACE);
        inspector_panel *inspector = dynamic_cast<inspector_panel *>(workspace.find_panel("inspector"));
        REQUIRE(inspector != nullptr);
        // editor UX round 2, item 8: Info is off by default, so the sweep turns it on to keep the stats card in it.
        editor.context().debug_draw().info = true;
        kit_test::kit_probe_scope probe;

        const auto check_clean = [&]() {
            CHECK(kit_test::canary_vertices() == 0);
            const std::string first = probe.stock_labels().empty() ? std::string() : probe.stock_labels().front();
            CHECK_MESSAGE(probe.stock_items() == 0, first);
            CHECK(kit.canary_warnings() == 0);
        };
        const auto sweep_frame = [&]() {
            session.frames(2);
            probe.reset();
            session.frame();
            check_clean();
            check_panels_drawn(session);
        };
        // The phase 4a panels in front of their nodes, then History, each frame clean and each panel's own widgets
        // drawn; then the phase 3 panels in front again.
        const auto sweep_phase_4a = [&]() {
            for (const std::string_view panel : PHASE_4A_PANELS) {
                REQUIRE(workspace.show_panel(panel));
                session.frames(2);
            }
            probe.reset();
            session.frame();
            check_clean();
            // Game's picture, Project Settings' first page, the asset table's rows and the AI session's request strip.
            CHECK(session.find(kit::widget_kind::PICTURE, "game_surface") != nullptr);
            CHECK(session.find(kit::widget_kind::SECTION, project_settings_panel::PROJECT_SECTION_KEY) != nullptr);
            CHECK(session.count(kit::widget_kind::PROPERTY_ROW) >= 1);
            CHECK(session.count(kit::widget_kind::TABLE_ROW) >= 1);
            CHECK(session.find(kit::widget_kind::BUTTON, ai_session_panel::SEND_KEY) != nullptr);
            // The window lies over the panels until it is closed.
            REQUIRE(workspace.close_panel("project_settings"));
            REQUIRE(workspace.show_panel(HISTORY_PANEL));
            session.frames(2);
            probe.reset();
            session.frame();
            check_clean();
            CHECK(session.count(kit::widget_kind::HISTORY_ROW) >= 1);
            // The phase 4b panels: the Profiler's plot, the Theme editor's tool row, then the Widget gallery at its top
            // (its own sweep draws every section), each frame clean.
            REQUIRE(workspace.show_panel(PROFILER_PANEL));
            session.frames(2);
            probe.reset();
            session.frame();
            check_clean();
            CHECK(session.find(kit::widget_kind::SPARKLINE, profiler_panel::FRAME_PLOT_KEY) != nullptr);
            REQUIRE(workspace.show_panel(theme_editor_panel::REGISTRY_NAME));
            session.frames(2);
            probe.reset();
            session.frame();
            check_clean();
            CHECK(session.find(kit::widget_kind::BUTTON, theme_editor_panel::SET_ACTIVE_KEY) != nullptr);
            REQUIRE(workspace.show_panel(widget_gallery_panel::REGISTRY_NAME));
            session.frames(3);
            probe.reset();
            session.frame();
            check_clean();
            CHECK(any_holds(texts_of(kit, kit::widget_kind::LABEL), "Every widget of the kit in every state"));
            REQUIRE(workspace.close_panel(widget_gallery_panel::REGISTRY_NAME));
            session.frames(2);
            for (const std::string_view panel : kit_test::MOCKUP_PANELS) {
                REQUIRE(workspace.show_panel(panel));
                session.frames(2);
            }
        };
        // editor UX round 2, OWNER ADDENDUM (more built-in themes): the sweep runs every built-in theme, the nine
        // added ones too (was the six of THEMES, which name the structural references).
        for (const theme &entry : builtin_themes()) {
            for (const f32 scale : {1.0f, 1.5f}) {
                CAPTURE(entry.name);
                CAPTURE(scale);
                session.show(entry.name, scale);
                // Paused, with four pins, and what the phase 4a gaps filled.
                sweep_frame();
                check_new_data(kit, session, scale);
                sweep_phase_4a();
                // The inspector scrolled to its end: the entity's own components, the guid's read-only row and the
                // prefab markers; then back to its top. editor UX round 2, items 13 and 13a: those show only in
                // Advanced, as the Entity section's Guid row and its groups (were sections of their own), so the sweep
                // turns Advanced on for this step.
                inspector->set_advanced(true);
                session.frames(2);
                const kit::record_item *block = session.find(kit::widget_kind::CONTAINER, "#entity");
                REQUIRE(block != nullptr);
                scope.set_mouse(block->bounds.centre(), false);
                ImGui::GetIO().AddMouseWheelEvent(0.0f, -100.0f);
                sweep_frame();
                CHECK(session.find(kit::widget_kind::PROPERTY_ROW, inspector_panel::GUID_KEY) != nullptr);
                CHECK(session.find(kit::widget_kind::PROPERTY_GROUP, "conjure.scene.prefab_link") != nullptr);
                ImGui::GetIO().AddMouseWheelEvent(0.0f, 100.0f);
                inspector->set_advanced(false);
                session.frames(2);
                session.away();
                // Playing.
                (void) editor.ok("play.resume");
                sweep_frame();
                // editor UX round 2, items 5 and 16a: the pill is gone, so the Persist panel's row of Cell (19)'s
                // position (named by the entity's name, "Cell", and the field) is sent to the inspector, which lights
                // the field's row in the persist tone.
                REQUIRE(workspace.show_panel("persist"));
                session.frames(2);
                probe.reset();
                session.frame();
                check_clean();
                const kit::record_item *row = nullptr;
                for (const kit::record_item &item : kit.record().items()) {
                    const std::string_view text = kit.record().text_of(item);
                    const bool cell = text.starts_with("Cell Transform > Position");
                    if (item.kind == kit::widget_kind::TABLE_ROW && cell) {
                        row = &item;
                        break;
                    }
                }
                REQUIRE(row != nullptr);
                ImGui::ActivateItemByID(row->id);
                session.frames(2);
                probe.reset();
                session.frame();
                check_clean();
                const kit::record_item *position = session.find(kit::widget_kind::PROPERTY_ROW, "/position");
                REQUIRE(position != nullptr);
                CHECK(inspector->reveal().highlighted() == position->id);
                (void) editor.ok("play.pause");
                sweep_frame();
            }
        }

        // Editing after Stop: the Persist panel's report of the last stop, with the pin Stop skipped (its entity was
        // destroyed in play), in every theme at both scales.
        (void) editor.ok("play.stop");
        for (const theme &entry : builtin_themes()) {
            for (const f32 scale : {1.0f, 1.5f}) {
                CAPTURE(entry.name);
                CAPTURE(scale);
                session.show(entry.name, scale);
                session.frames(2);
                probe.reset();
                session.frame();
                check_clean();
                // The skipped pin's row in the report's table.
                CHECK(session.count(kit::widget_kind::TABLE_ROW) >= 1);
                CHECK(session.count(kit::widget_kind::TREE_ROW) > 10);
                CHECK(session.count(kit::widget_kind::SECTION) >= 3);
                sweep_phase_4a();
            }
        }
    }
#endif

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    TEST_CASE("default_layout - the Grid Sweeper layout matches the approved editor's structural references in six "
      "themes [kit_conformance]") {
        // 3.16.10 item 5: the frame record's rectangles within 1 px of the references at 1600 x 867, fills and edges
        // as token names, fonts as type roles. editor UX round 2, section 0: the references are the approved editor's
        // (tests/editor/data/kit_layout, version 2), no longer the mockup's 3.16.3; with --conjure-update-golden the
        // case captures them instead (capture_reference), run only from the build whose Midnight render the owner
        // approved, never to make a failing run pass. They stay the six golden themes (THEMES).
        const std::filesystem::path fonts = editor_test::bundled_font_folder();
        editor_test::headless_editor_options options = {};
        options.projectName = "grid_sweeper";
        editor_test::headless_editor editor(options);
        const kit_test::grid_sweeper sweeper = kit_test::build_grid_sweeper(editor);
        imgui_frame_scope scope(DISPLAY);
        ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        kit::kit_context kit;
        const kit::current_kit_scope current(kit);
        kit.set_canary_enabled(true);
        editor_workspace workspace;
        kit_test::grid_sweeper_layout session(editor, workspace, scope, kit, fonts);
        session.show("Midnight", 1.0f);
        set_up(editor, workspace, session);
        REQUIRE(editor.context().selection().primary().to_string() == sweeper.cell19);

        // As opened, the tree shows the selection that existed when it first drew: Cell (19)'s row, below the fold of
        // the tree's top (the phase 3 checkpoint), within the tree's window.
        const ImGuiWindow *tree = session.hierarchy_tree();
        REQUIRE(tree != nullptr);
        CHECK(tree->Scroll.y > 0.0f);
        const kit::record_item *selected = nullptr;
        for (const kit::record_item &item : kit.record().items()) {
            if (item.kind == kit::widget_kind::TREE_ROW && item.fill == kit::colour_token::ACCENT_SOFT) {
                selected = &item;
            }
        }
        REQUIRE(selected != nullptr);
        CHECK(selected->bounds.min.y >= tree->InnerRect.Min.y);
        CHECK(selected->bounds.max.y <= tree->InnerRect.Max.y);
        // The references show the tree's top, the scene's row first, as the mockup does.
        hierarchy_tree_at_top(session);

        const region_lookup windows = panel_window;
        const bool capture = testing::environment().updateGoldens;
        for (const theme_file &entry : THEMES) {
            CAPTURE(entry.name);
            session.show(entry.name, 1.0f);
            const std::filesystem::path file = reference_file(entry.file);
            core::result<core::json::document> parsed = core::json::document::parse_file(file);
            REQUIRE_MESSAGE(parsed.has_value(), file.generic_string());
            const core::json::value reference = parsed.value().root();
            // editor UX round 2, section 0: version 2, the captured references (was 1, written by hand).
            REQUIRE(reference["version"].as_i64() == 2);
            REQUIRE(reference["theme"].as_string() == entry.name);
            REQUIRE(reference["display"][0].as_f32() == DISPLAY.x);
            REQUIRE(reference["display"][1].as_f32() == DISPLAY.y);
            REQUIRE(reference["scale"].as_f32() == 1.0f);
            const f32 tolerance = reference["tolerance"].as_f32();
            REQUIRE(tolerance == 1.0f);
            REQUIRE(reference["items"].size() > 50);
            const kit::frame_record &record = kit.record();
            std::vector<std::string> missing = {};
            if (capture) {
                core::json::document captured = parsed.value();
                missing = capture_reference(captured, record, windows);
                if (missing.empty()) {
                    write_reference(captured, file);
                }
            } else {
                const auto compare = [&](usize, const core::json::value &item, const kit::record_item &found) {
                    const std::string_view name = item["name"].as_string();
                    CAPTURE(name);
                    check_entry(found, item, tolerance);
                };
                missing = match_entries(record, reference, windows, compare);
            }
            // An entry whose selector finds nothing fails in both modes: a person edits or removes it, citing its
            // spec item (the capture then writes nothing).
            for (const std::string &name : missing) {
                CAPTURE(name);
                FAIL_CHECK("no item of the frame record matches the entry's selector");
            }
        }

        // The flush panels start under the bar's 1 px line to the pixel, as 3.16.3 puts them: the tolerance above
        // would let a body start on the line, which then hides its first row.
        session.show("Midnight", 1.0f);
        const kit::record_item *tab = session.find(kit::widget_kind::CONTAINER, "viewport");
        REQUIRE(tab != nullptr);
        constexpr std::array<std::string_view, 3> BODIES = {
            "options", "filter_strip", inspector_panel::ENTITY_BLOCK_KEY,
        };
        for (const std::string_view key : BODIES) {
            CAPTURE(key);
            const kit::record_item *body = session.find(kit::widget_kind::CONTAINER, key);
            REQUIRE(body != nullptr);
            CHECK(body->bounds.min.y == tab->bounds.max.y + 1.0f);
        }
        const kit::record_item *picture = session.find(kit::widget_kind::PICTURE, "picture");
        REQUIRE(picture != nullptr);
        CHECK(picture->bounds.min.y == 130.0f);
        CHECK(picture->bounds.height() == 476.0f);
        // editor UX round 2, item 8: Info is off by default, so the default layout shows no stats card (the
        // references' stats chip entry is gone), while the view-axes disc still shows.
        CHECK(session.find(kit::widget_kind::OVERLAY, "stats") == nullptr);
        CHECK(session.find(kit::widget_kind::OVERLAY, "view_axes") != nullptr);
        // The console's time column (3.16.3, .log) is no item of its own: a line's text leads with its time.
        const kit::record_item *line = session.find(kit::widget_kind::LOG_ROW, "row");
        REQUIRE(line != nullptr);
        CHECK(starts_with_time(kit.record().text_of(*line)));
    }

    TEST_CASE("default_layout - capture rewrites only the keys an entry gives and fails a selector that finds "
      "nothing") {
        // editor UX round 2, section 0: the structural case's capture mode on an in-memory reference (no file is
        // written). An entry keeps its name, selector and note; only the rect and token keys it already gives take
        // the recorded item's values, and none is added. An entry whose selector finds nothing (a removed widget, a
        // "within" naming no entry or panel window, a hand-measured "inside" region left over from version 1) is named
        // and left as it was.
        kit::frame_record record;
        record.begin_frame(1);
        kit::record_item play = {};
        play.kind = kit::widget_kind::TOGGLE;
        play.bounds = kit::rect::at(math::vec2(745.0f, 34.0f), math::vec2(34.0f, 26.0f));
        play.fill = kit::colour_token::PLAY_SOFT;
        play.line = kit::colour_token::CONTROL_LINE;
        play.text = kit::colour_token::PLAY_TEXT;
        play.role = kit::type_role::CONTROL;
        (void) record.add(play, "play.play");
        // Two rows keyed alike, the first in the Console's window, the second in Persist's at a half pixel.
        kit::record_item row = {};
        row.kind = kit::widget_kind::TABLE_ROW;
        row.bounds = kit::rect::at(math::vec2(960.0f, 640.0f), math::vec2(600.0f, 22.0f));
        row.text = kit::colour_token::BODY_TEXT;
        (void) record.add(row, "row");
        row.bounds = kit::rect::at(math::vec2(10.0f, 660.5f), math::vec2(900.0f, 22.0f));
        row.text = kit::colour_token::MUTED;
        (void) record.add(row, "row");
        const region_lookup windows = [](std::string_view registry) -> std::optional<kit::rect> {
            if (registry == "persist") {
                return kit::rect::at(math::vec2(0.0f, 607.0f), math::vec2(946.0f, 236.0f));
            }
            if (registry == "console") {
                return kit::rect::at(math::vec2(947.0f, 607.0f), math::vec2(653.0f, 236.0f));
            }
            return std::nullopt;
        };
        constexpr std::string_view REFERENCE = R"({
            "version": 2,
            "items": [
                {"name": "Play", "select": {"kind": "toggle", "key": "play.play"}, "rect": {"x": 0, "w": 0},
                  "tokens": {"fill": "clear", "role": "body"}, "note": "kept"},
                {"name": "A pin's row", "select": {"kind": "table_row", "key": "row", "within": "persist"},
                  "rect": {"y": 0, "bottom": 0}, "tokens": {"text": "clear"}},
                {"name": "Play's own row", "select": {"kind": "table_row", "key": "row", "within": "Play"},
                  "rect": {"x": 3}},
                {"name": "The pill", "select": {"kind": "button", "key": "persist"}, "rect": {"x": 5, "y": 6},
                  "tokens": {"fill": "persistSoft"}},
                {"name": "Nowhere", "select": {"kind": "table_row", "key": "row", "within": "no_such_panel"},
                  "rect": {"x": 7}},
                {"name": "Hand-measured", "select": {"kind": "table_row", "key": "row", "inside": [0, 0, 1600, 867]},
                  "rect": {"x": 9}}
            ]
        })";
        core::result<core::json::document> parsed = core::json::document::parse(REFERENCE);
        CONJURE_REQUIRE_OK(parsed);
        const core::json::document before = parsed.value();
        core::json::document reference = parsed.value();

        const std::vector<std::string> missing = capture_reference(reference, record, windows);
        CHECK(missing == std::vector<std::string>{"Play's own row", "The pill", "Nowhere", "Hand-measured"});
        const core::json::value items = reference.root()["items"];
        REQUIRE(items.size() == 6);
        // Play: x and w rewritten, nothing added; fill and role rewritten, line and text not added.
        const core::json::value captured = items[0];
        CHECK(captured["name"] == before.root()["items"][0]["name"]);
        CHECK(captured["select"] == before.root()["items"][0]["select"]);
        CHECK(captured["note"].as_string() == "kept");
        CHECK(captured["rect"].size() == 2);
        CHECK(captured["rect"]["x"].as_f32() == 745.0f);
        CHECK(captured["rect"]["w"].as_f32() == 34.0f);
        CHECK(captured["tokens"].size() == 2);
        CHECK(captured["tokens"]["fill"].as_string() == "playSoft");
        CHECK(captured["tokens"]["role"].as_string() == "control");
        // The row within Persist's window, not the Console's first: its top and bottom, a half pixel kept.
        const core::json::value pinRow = items[1];
        CHECK(pinRow["rect"].size() == 2);
        CHECK(pinRow["rect"]["y"].as_f32() == 660.5f);
        CHECK(pinRow["rect"]["bottom"].as_f32() == 682.5f);
        CHECK(pinRow["tokens"]["text"].as_string() == "muted");
        // The entries that found nothing are as they were.
        for (const usize index : {usize{2}, usize{3}, usize{4}, usize{5}}) {
            CAPTURE(index);
            CHECK(items[index] == before.root()["items"][index]);
        }
        CHECK(reference.root()["version"].as_i64() == 2);

        // Compared with the record, the captured entries match within no tolerance; the others still fail.
        std::vector<std::string> compared = {};
        const std::vector<std::string> stillMissing = match_entries(
          record,
          reference.root(),
          windows,
          [&](usize, const core::json::value &entry, const kit::record_item &item) {
              compared.emplace_back(entry["name"].as_string());
              check_entry(item, entry, 0.0f);
          }
        );
        CHECK(compared == std::vector<std::string>{"Play", "A pin's row"});
        CHECK(stillMissing == missing);
    }
#endif

    TEST_CASE("default_layout - a panel first opened floating takes a usable size, centred in the work area") {
        // The v11 images: Edit > Preferences > Themes floated the Theme editor at (60, 60), 234 x 67, the size of its
        // first frame's tool row, in every theme; the user had to drag a corner before seeing anything. A panel ImGui
        // has no settings for now opens at the size it names (FLOATING_PANEL_WIDTH by FLOATING_PANEL_HEIGHT unless
        // set), held to the work area and centred in it; one the layout already placed keeps its place.
        const std::filesystem::path fonts = editor_test::bundled_font_folder();
        editor_test::headless_editor_options options = {};
        options.projectName = "grid_sweeper";
        editor_test::headless_editor editor(options);
        imgui_frame_scope scope(DISPLAY);
        kit::kit_context kit;
        const kit::current_kit_scope current(kit);
        editor_workspace workspace;
        kit_test::grid_sweeper_layout session(editor, workspace, scope, kit, fonts);
        session.show("Midnight", 1.0f);
        set_up(editor, workspace, session);
        const ImGuiViewport &viewport = *ImGui::GetMainViewport();
        const math::vec2 workMin(viewport.WorkPos.x, viewport.WorkPos.y);
        const math::vec2 workSize(viewport.WorkSize.x, viewport.WorkSize.y);
        struct floating_panel {
            std::string_view registry = {};
            math::vec2 size = math::vec2(0.0f, 0.0f);
        };
        const std::array<floating_panel, 2> PANELS = {{
            {theme_editor_panel::REGISTRY_NAME,
              math::vec2(theme_editor_panel::FLOATING_WIDTH, theme_editor_panel::FLOATING_HEIGHT)},
            {widget_gallery_panel::REGISTRY_NAME,
              math::vec2(widget_gallery_panel::FLOATING_WIDTH, widget_gallery_panel::FLOATING_HEIGHT)},
        }};
        for (const floating_panel &panel : PANELS) {
            CAPTURE(panel.registry);
            REQUIRE(workspace.show_panel(panel.registry));
            session.frames(4);
            const kit::rect expected = kit::first_floating_place(panel.size, workMin, workSize, kit.tokens());
            const kit::rect node = floating_node(panel.registry);
            CHECK(node.min.x == doctest::Approx(expected.min.x));
            CHECK(node.min.y == doctest::Approx(expected.min.y));
            CHECK(node.width() == doctest::Approx(expected.width()));
            CHECK(node.height() == doctest::Approx(expected.height()));
            // Inside the work area, and far from the 234 x 67 of its first frame's contents.
            CHECK(node.min.y >= workMin.y);
            CHECK(node.max.y <= workMin.y + workSize.y);
            CHECK(node.height() > 400.0f);
            // The panel keeps its place when shown again: ImGui places only a window it has no settings for.
            const ImGuiWindow *window = registry_window(panel.registry);
            const ImGuiDockNode *root = ImGui::DockNodeGetRootNode(window->DockNode);
            ImGui::DockBuilderSetNodePos(root->ID, ImVec2(expected.min.x + 40.0f, expected.min.y + 20.0f));
            session.frames(2);
            REQUIRE(floating_node(panel.registry).min.x == doctest::Approx(expected.min.x + 40.0f));
            workspace.find_panel(panel.registry)->set_open(false);
            session.frames(2);
            REQUIRE(workspace.show_panel(panel.registry));
            session.frames(3);
            CHECK(floating_node(panel.registry).min.x == doctest::Approx(expected.min.x + 40.0f));
            workspace.find_panel(panel.registry)->set_open(false);
            session.frames(2);
        }
        // The Export window is a prompt: 420 px wide, as tall as its form, centred, and in no node.
        REQUIRE(workspace.show_panel("export"));
        session.frames(4);
        const ImGuiWindow *prompt = registry_window("export");
        CHECK(prompt->DockNode == nullptr);
        CHECK(prompt->Size.x == doctest::Approx(420.0f));
        const ImVec2 middle = viewport.GetCenter();
        CHECK(std::abs(prompt->Pos.x + prompt->Size.x * 0.5f - middle.x) <= 1.0f);
        CHECK(std::abs(prompt->Pos.y + prompt->Size.y * 0.5f - middle.y) <= 1.0f);
        // The Theme editor's size at 1600 x 867: 560 by 700, the work area's 775 px less a tab bar's height each side
        // leaving room for it.
        const kit::rect themes = kit::first_floating_place(
          math::vec2(theme_editor_panel::FLOATING_WIDTH, theme_editor_panel::FLOATING_HEIGHT),
          workMin,
          workSize,
          kit.tokens()
        );
        CHECK(themes.width() == 560.0f);
        CHECK(themes.height() == 700.0f);
    }

    TEST_CASE("default_layout - a floating panel has an edge and a shadow, and stands apart in every theme") {
        // The v11 images: the Theme editor floated with no edge or shadow, its left edge the Hierarchy's colour (0 in
        // CIEDE2000) and, in High contrast, black on black all round. A floating node now has a popup's frame: a 1 px
        // POPUP_LINE edge over everything its windows drew, and a SHADE shadow outside it over the panels behind.
        const std::filesystem::path fonts = editor_test::bundled_font_folder();
        editor_test::headless_editor_options options = {};
        options.projectName = "grid_sweeper";
        editor_test::headless_editor editor(options);
        imgui_frame_scope scope(DISPLAY);
        kit::kit_context kit;
        const kit::current_kit_scope current(kit);
        editor_workspace workspace;
        kit_test::grid_sweeper_layout session(editor, workspace, scope, kit, fonts);
        session.show("Midnight", 1.0f);
        set_up(editor, workspace, session);
        REQUIRE(workspace.show_panel(theme_editor_panel::REGISTRY_NAME));
        session.frames(4);
        // editor UX round 2, OWNER ADDENDUM (more built-in themes): every built-in theme, the nine added ones too.
        for (const theme &file : builtin_themes()) {
            CAPTURE(file.name);
            session.show(file.name, 1.0f);
            session.frames(2);
            const kit::token_set &tokens = kit.tokens();
            const kit::rect node = floating_node(theme_editor_panel::REGISTRY_NAME);
            const ImGuiWindow *themes = registry_window(theme_editor_panel::REGISTRY_NAME);
            const ImGuiWindow *host = themes->DockNode->HostWindow;
            REQUIRE(host != nullptr);
            // The edge: POPUP_LINE round the node (at its four corners), on the list drawn last of the node's windows
            // (over its body's sections, which fill to the panel's edges), after every list the node's windows drew.
            const theme_colour line = tokens.colour(kit::colour_token::POPUP_LINE);
            const std::vector<int> edged = lists_framing(line, node);
            REQUIRE_FALSE(edged.empty());
            const int edge = edged.back();
            CHECK(edge >= draw_list_index(*host));
            CHECK(edge >= draw_list_index(*themes));
            for (const ImGuiWindow *window : ImGui::GetCurrentContext()->Windows) {
                const bool inside = window->RootWindowDockTree == host->RootWindowDockTree;
                const bool over = (window->Flags & (ImGuiWindowFlags_Popup | ImGuiWindowFlags_Tooltip)) != 0;
                if (inside && !over && window->Active && !window->Hidden) {
                    CAPTURE(std::string(window->Name));
                    CHECK(draw_list_index(*window) <= edge);
                }
            }
            // It stands apart from the panels under it: MIN_STATE_STEP from panel, and in High contrast a graphic's
            // contrast against its black.
            CHECK(theme_colour_difference(line, tokens.colour(kit::colour_token::PANEL)) >= kit::MIN_STATE_STEP);
            if (file.name == "High contrast") {
                CHECK(theme_contrast_ratio(line, tokens.colour(kit::colour_token::PANEL)) >= kit::MIN_ICON_CONTRAST);
            }
            // The shadow: SHADE's layers (a quarter of its opacity each) outside the node, on the host's list, and
            // none of them over the node itself.
            theme_colour shade = tokens.colour(kit::colour_token::SHADE);
            shade.a = static_cast<u8>(std::lround(static_cast<f32>(shade.a) / static_cast<f32>(kit::SHADOW_LAYERS)));
            const kit::rect below{
              math::vec2(node.min.x, node.max.y + 1.0f),
              math::vec2(node.max.x, node.max.y + 12.0f),
            };
            const std::vector<int> shaded = lists_with(shade, below);
            REQUIRE_FALSE(shaded.empty());
            CHECK(shaded.front() == draw_list_index(*host));
            const ImDrawList &hostList = *host->DrawList;
            const ImU32 shadePacked = IM_COL32(shade.r, shade.g, shade.b, shade.a);
            for (const ImDrawCmd &command : hostList.CmdBuffer) {
                // Every command that draws shade is clipped outside the node.
                const kit::rect clip{
                  math::vec2(command.ClipRect.x, command.ClipRect.y),
                  math::vec2(command.ClipRect.z, command.ClipRect.w),
                };
                bool shades = false;
                for (u32 index = 0; index < command.ElemCount; ++index) {
                    const ImDrawIdx vertex = hostList.IdxBuffer[static_cast<int>(command.IdxOffset + index)];
                    const ImDrawVert &drawn = hostList.VtxBuffer[static_cast<int>(command.VtxOffset + vertex)];
                    shades = shades || drawn.col == shadePacked;
                }
                if (shades) {
                    const bool outside = clip.max.x <= node.min.x || clip.min.x >= node.max.x ||
                      clip.max.y <= node.min.y || clip.min.y >= node.max.y;
                    CHECK(outside);
                }
            }
        }
        // A docked panel has neither: the Hierarchy's node is the dockspace's.
        const kit::rect hierarchy = [] {
            const ImGuiWindow *window = registry_window("hierarchy");
            return kit::rect::at(
              math::vec2(window->Pos.x, window->Pos.y),
              math::vec2(window->Size.x, window->Size.y)
            );
        }();
        const theme_colour line = kit.tokens().colour(kit::colour_token::POPUP_LINE);
        CHECK(lists_framing(line, hierarchy).empty());
    }

    TEST_CASE("regression - phase5 images v12-3 a floating panel's shadow stays inside the work area") {
        // The v12 images: History undocked and held flush to the work area's bottom (607 to 843) darkened the top
        // 12 px of the status bar's fill by 7 to 12 in CIEDE2000 (Aurora 16 to 20), a dark band under the panel. The
        // shadow's layers are clipped to the work area now: none reaches the status bar, or the toolbar above.
        const std::filesystem::path fonts = editor_test::bundled_font_folder();
        editor_test::headless_editor_options options = {};
        options.projectName = "grid_sweeper";
        editor_test::headless_editor editor(options);
        imgui_frame_scope scope(DISPLAY);
        kit::kit_context kit;
        const kit::current_kit_scope current(kit);
        editor_workspace workspace;
        kit_test::grid_sweeper_layout session(editor, workspace, scope, kit, fonts);
        session.show("Aurora", 1.0f);
        set_up(editor, workspace, session);
        REQUIRE(workspace.show_panel(HISTORY_PANEL));
        session.frames(2);
        ImGui::DockContextQueueUndockWindow(ImGui::GetCurrentContext(), registry_window(HISTORY_PANEL));
        session.frames(4);
        const ImGuiViewport &viewport = *ImGui::GetMainViewport();
        const kit::rect work = kit::rect::at(
          math::vec2(viewport.WorkPos.x, viewport.WorkPos.y),
          math::vec2(viewport.WorkSize.x, viewport.WorkSize.y)
        );
        theme_colour shade = kit.tokens().colour(kit::colour_token::SHADE);
        shade.a = static_cast<u8>(std::lround(static_cast<f32>(shade.a) / static_cast<f32>(kit::SHADOW_LAYERS)));
        const ImU32 shadePacked = IM_COL32(shade.r, shade.g, shade.b, shade.a);
        // Held flush to the work area's bottom, then to its top: every command that draws the shadow is clipped
        // inside the work area, and the shadow still shows along the node's sides.
        const ImGuiWindow *history = registry_window(HISTORY_PANEL);
        const ImGuiDockNode *root = ImGui::DockNodeGetRootNode(history->DockNode);
        REQUIRE(root != nullptr);
        REQUIRE(root->IsFloatingNode());
        const ImGuiID node = root->ID;
        const f32 height = root->Size.y;
        REQUIRE(height < work.height());
        for (const f32 top : {work.max.y - height, work.min.y}) {
            CAPTURE(top);
            ImGui::DockBuilderSetNodePos(node, ImVec2(120.0f, top));
            session.frames(3);
            const kit::rect area = floating_node(HISTORY_PANEL);
            REQUIRE(area.min.y == doctest::Approx(top));
            const ImGuiWindow *host = registry_window(HISTORY_PANEL)->DockNode->HostWindow;
            REQUIRE(host != nullptr);
            usize shading = 0;
            for (const ImDrawCmd &command : host->DrawList->CmdBuffer) {
                bool shades = false;
                for (u32 index = 0; index < command.ElemCount; ++index) {
                    const ImDrawIdx vertex = host->DrawList->IdxBuffer[static_cast<int>(command.IdxOffset + index)];
                    shades = shades || host->DrawList->VtxBuffer[static_cast<int>(command.VtxOffset + vertex)].col ==
                      shadePacked;
                }
                if (!shades) {
                    continue;
                }
                ++shading;
                CHECK(command.ClipRect.y >= work.min.y);
                CHECK(command.ClipRect.w <= work.max.y);
                CHECK(command.ClipRect.x >= work.min.x);
                CHECK(command.ClipRect.z <= work.max.x);
            }
            // The left and right bands at least, and the band on the side away from the bar.
            CHECK(shading >= 3);
        }
    }

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    TEST_CASE("default_layout - an overlay scrollbar takes the pointer over its strip at panel edges, hides at rest") {
        // phase4b fix.md's open issue: ImGui's scrollbar takes the mouse only in the middle 2 px of the 6 px strip, and
        // that lay inside the 4 px a dock splitter or a floating panel's resize border hit-tests inside its edge, so a
        // bar there could not be grabbed (the Hierarchy's tree beside its splitter, the Theme editor's body at its
        // border). The strip keeps clear of that padding now and takes the pointer over its whole width. And the v11
        // images: its thumb showed at rest; it shows while the pointer is over its view or the view scrolls, then
        // lingers and fades, as overlay scrollbars do.
        const std::filesystem::path fonts = editor_test::bundled_font_folder();
        editor_test::headless_editor_options options = {};
        options.projectName = "grid_sweeper";
        editor_test::headless_editor editor(options);
        const kit_test::grid_sweeper sweeper = kit_test::build_grid_sweeper(editor);
        REQUIRE_FALSE(sweeper.cell19.empty());
        imgui_frame_scope scope(DISPLAY);
        kit::kit_context kit;
        const kit::current_kit_scope current(kit);
        editor_workspace workspace;
        kit_test::grid_sweeper_layout session(editor, workspace, scope, kit, fonts);
        session.show("Midnight", 1.0f);
        set_up(editor, workspace, session);
        const f32 padding = ImGui::GetStyle().WindowBorderHoverPadding;
        REQUIRE(padding >= 4.0f);
        // The grab's colours (CONTROL_LINE, a mix, MUTED) are the fields' edges and texts too, and the Theme editor's
        // rows reach under the strip: while a bar is checked its grab is drawn in colours nothing else uses.
        ImGuiStyle &style = ImGui::GetStyle();
        const std::array<ImVec4, 3> stock = {
            style.Colors[ImGuiCol_ScrollbarGrab],
            style.Colors[ImGuiCol_ScrollbarGrabHovered],
            style.Colors[ImGuiCol_ScrollbarGrabActive],
        };
        style.Colors[ImGuiCol_ScrollbarGrab] = ImVec4(251.0f / 255.0f, 7.0f / 255.0f, 233.0f / 255.0f, 1.0f);
        style.Colors[ImGuiCol_ScrollbarGrabHovered] = ImVec4(7.0f / 255.0f, 251.0f / 255.0f, 233.0f / 255.0f, 1.0f);
        style.Colors[ImGuiCol_ScrollbarGrabActive] = ImVec4(233.0f / 255.0f, 7.0f / 255.0f, 251.0f / 255.0f, 1.0f);
        const auto check_grab = [&](ImGuiWindow *view, std::string_view where) {
            CAPTURE(where);
            REQUIRE(view != nullptr);
            REQUIRE(view->ScrollMax.y > 0.0f);
            const kit::rect bar = kit::detail::overlay_scrollbar_frame(*view);
            REQUIRE_FALSE(bar.empty());
            const ImGuiWindow &root = *view->RootWindow;
            // Clear of the root's right edge by the hover padding, the style's scrollbar size wide.
            CHECK(bar.max.x <= root.Pos.x + root.Size.x - padding);
            CHECK(bar.width() == doctest::Approx(ImGui::GetStyle().ScrollbarSize));
            // At rest, away from it, no grab is drawn.
            session.away();
            const f64 restAfter = kit::detail::OVERLAY_SCROLLBAR_LINGER + kit::detail::OVERLAY_SCROLLBAR_FADE;
            session.frames(static_cast<int>(60.0 * restAfter) + 2);
            CHECK(grab_vertices(*view, bar) == 0);
            // Every column of the strip takes the pointer (its edges, where ImGui's grab began 2 px in, included),
            // and the grab shows under it.
            const ImGuiID id = ImGui::GetWindowScrollbarID(view, ImGuiAxis_Y);
            for (const f32 x : {bar.min.x + 0.5f, bar.centre().x, bar.max.x - 0.5f}) {
                CAPTURE(x);
                scope.set_mouse(math::vec2(x, bar.min.y + 4.0f), false);
                session.frames(3);
                CHECK(ImGui::GetCurrentContext()->HoveredId == id);
                CHECK(grab_vertices(*view, bar) > 0);
            }
            // Its lowest row takes the pointer too: a floating node's resize grip, hit-tested before any item, reached
            // 12 px up its corner and took the strip's last 8 px (the review of the phase 5 polish).
            for (const f32 x : {bar.min.x + 0.5f, bar.max.x - 0.5f}) {
                CAPTURE(x);
                scope.set_mouse(math::vec2(x, bar.max.y - 1.0f), false);
                session.frames(3);
                CHECK(ImGui::GetCurrentContext()->HoveredId == id);
            }
            // Pressed at its right column and dragged down, it scrolls.
            const math::vec2 at(bar.max.x - 0.5f, bar.min.y + 4.0f);
            ImGui::SetScrollY(view, 0.0f);
            session.frames(2);
            scope.set_mouse(at, false);
            session.frames(2);
            scope.set_mouse(at, true);
            session.frames(2);
            scope.set_mouse(at + math::vec2(0.0f, 60.0f), true);
            session.frames(3);
            scope.set_mouse(at + math::vec2(0.0f, 60.0f), false);
            session.frames(2);
            CHECK(view->Scroll.y > 0.0f);
            // Left alone it lingers, then fades out.
            session.away();
            session.frames(static_cast<int>(60.0 * kit::detail::OVERLAY_SCROLLBAR_LINGER) - 10);
            CHECK(grab_vertices(*view, bar) > 0);
            session.frames(static_cast<int>(60.0 * kit::detail::OVERLAY_SCROLLBAR_FADE) + 20);
            CHECK(grab_vertices(*view, bar) == 0);
            // A scroll alone (the wheel's, the keyboard's) shows it while the pointer is elsewhere.
            ImGui::SetScrollY(view, 0.0f);
            session.frames(2);
            CHECK(grab_vertices(*view, bar) > 0);
            ImGui::SetScrollY(view, 0.0f);
        };
        // The Hierarchy's tree beside the dock splitter at x 262.
        check_grab(session.hierarchy_tree(), "hierarchy beside its splitter");
        // History's list (a list view) beside the dock splitter at x 946, then floating in a node of its own, inside
        // its resize border: the v12 images found ImGui's own scrollbar there, of whose 6 columns none scrolled.
        REQUIRE(workspace.show_panel(HISTORY_PANEL));
        session.frames(3);
        check_grab(view_of(kit, history_panel::ENTRIES_KEY), "history beside its splitter");
        ImGui::DockContextQueueUndockWindow(ImGui::GetCurrentContext(), registry_window(HISTORY_PANEL));
        session.frames(4);
        (void) floating_node(HISTORY_PANEL);
        check_grab(view_of(kit, history_panel::ENTRIES_KEY), "history floating");
        workspace.find_panel(HISTORY_PANEL)->set_open(false);
        session.frames(2);
        // The Theme editor's body inside its floating node's resize border.
        REQUIRE(workspace.show_panel(theme_editor_panel::REGISTRY_NAME));
        session.frames(4);
        ImGuiWindow *body = nullptr;
        const ImGuiWindow *themes = registry_window(theme_editor_panel::REGISTRY_NAME);
        for (ImGuiWindow *window : ImGui::GetCurrentContext()->Windows) {
            const bool content = std::string_view(window->Name).find("##panel_content") != std::string_view::npos;
            if (content && window->ParentWindow == themes) {
                body = window;
            }
        }
        check_grab(body, "theme editor at its border");
        style.Colors[ImGuiCol_ScrollbarGrab] = stock[0];
        style.Colors[ImGuiCol_ScrollbarGrabHovered] = stock[1];
        style.Colors[ImGuiCol_ScrollbarGrabActive] = stock[2];
    }
#endif

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    TEST_CASE("default_layout - reverse pass: every PRIMITIVE stock colour shows somewhere the editor draws "
      "[kit_conformance]") {
        // 3.16.7 item 5: the stock table cannot rot. Each PRIMITIVE colour gets a colour of its own (mark_of) and the
        // editor is driven through the states that draw ImGui's own primitives: at rest (windows, borders, the dock
        // splitters, tab bars and tabs), a dock tab under the pointer, a body's scrollbar grab under the pointer and
        // held, a text field's selection, a modal dialog, a floating panel's resize grip and border under the pointer
        // and held, a legacy module panel's stock widgets (text, a hint, a separator, a bordered table, a tooltip, the
        // keyboard's cursor, a drop target, its scrollbar), and a dock tab dragged over another node (the docking
        // preview and its drop boxes). Every PRIMITIVE colour must have been drawn in by then: one that never is
        // belongs to HIDDEN.
        const std::filesystem::path fonts = editor_test::bundled_font_folder();
        editor_test::headless_editor_options options = {};
        options.projectName = "grid_sweeper";
        editor_test::headless_editor editor(options);
        const kit_test::grid_sweeper sweeper = kit_test::build_grid_sweeper(editor);
        REQUIRE_FALSE(sweeper.cell19.empty());
        modules::module_manager &manager = *editor.context().modules();
        editor_test::ui_plugin_probe &plugin = editor_test::ui_plugin();
        CONJURE_REQUIRE_OK(manager.load(editor_test::add_ui_plugin(editor)));
        plugin.legacyShowcase = true;
        imgui_frame_scope scope(DISPLAY);
        ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        kit::kit_context kit;
        const kit::current_kit_scope current(kit);
        kit.set_canary_enabled(true);
        editor_workspace workspace;
        kit_test::grid_sweeper_layout session(editor, workspace, scope, kit, fonts);
        session.show("Midnight", 1.0f);
        set_up(editor, workspace, session);

        std::set<i32> seen = {};
        bool modal = false;
        const auto frame = [&]() {
            workspace.update(editor.context());
            scope.begin_frame();
            {
                const editor_test::kit_frame kitFrame(editor.context());
                workspace.draw(editor.context());
                // A modal dialog over the editor, as its prompts draw one (the kit's modal_dialog).
                if (modal && !kit::is_popup_open("reverse_pass_modal")) {
                    kit::open_popup("reverse_pass_modal");
                }
                kit::modal_dialog dialog("reverse_pass_modal", {.title = "Unsaved changes"});
                if (dialog.open() && !modal) {
                    dialog.close();
                }
            }
            scope.end_frame();
            collect_marks(seen);
        };
        const auto frames = [&](int count) {
            for (int index = 0; index < count; ++index) {
                frame();
            }
        };
        const auto window_of = [](std::string_view registry) {
            const std::string name = "###" + std::string(registry);
            ImGuiWindow *window = ImGui::FindWindowByName(name.c_str());
            REQUIRE_MESSAGE(window != nullptr, registry);
            return window;
        };
        const auto pointer = [&](const math::vec2 &at, bool down, int count) {
            scope.set_mouse(at, down);
            frames(count);
        };
        const auto away = [&]() {
            pointer(math::vec2(-FLT_MAX, -FLT_MAX), false, 2);
        };

        // Every PRIMITIVE colour marked.
        std::vector<const kit::stock_colour *> primitives = {};
        for (const kit::stock_colour &entry : kit::stock_colours()) {
            if (entry.group == kit::stock_group::PRIMITIVE) {
                primitives.push_back(&entry);
                ImGui::GetStyle().Colors[entry.index] = mark_of(entry.index);
            }
        }
        REQUIRE_FALSE(primitives.empty());

        // At rest.
        away();
        // A dock tab under the pointer (the console's, among the bottom node's tabs).
        const ImGuiWindow *console = window_of("console");
        const ImRect tab = console->DC.DockTabItemRect;
        REQUIRE(tab.GetWidth() > 0.0f);
        pointer(math::vec2(tab.GetCenter().x, tab.GetCenter().y), false, 4);
        away();
        // A scrolling body's overlay scrollbar: the Project page of Project Settings, whose window (#492) is dragged to
        // its least size, its grab (at the top) under the pointer, then held.
        REQUIRE(workspace.show_panel("project_settings"));
        auto *pages = dynamic_cast<project_settings_panel *>(workspace.find_panel("project_settings"));
        REQUIRE(pages != nullptr);
        pages->show_page(project_settings_panel::PROJECT_SECTION_KEY);
        frames(3);
        const ImGuiWindow *settings = window_of("project_settings");
        ImGui::SetWindowSize(settings->Name, ImVec2(kit::OWN_WINDOW_LEAST.x, kit::OWN_WINDOW_LEAST.y));
        frames(3);
        const ImGuiWindow *body = nullptr;
        for (const ImGuiWindow *window : ImGui::GetCurrentContext()->Windows) {
            const bool content = std::string_view(window->Name).find("##panel_content") != std::string_view::npos;
            if (content && window->ParentWindow == settings) {
                body = window;
            }
        }
        REQUIRE(body != nullptr);
        REQUIRE(body->ScrollMax.y > 0.0f);
        REQUIRE(body->Scroll.y == 0.0f);
        const kit::rect bar = kit::detail::overlay_scrollbar_frame(*body);
        REQUIRE_FALSE(bar.empty());
        const math::vec2 grab(bar.centre().x, bar.min.y + 6.0f);
        pointer(grab, false, 4);
        pointer(grab, true, 3);
        pointer(grab, false, 2);
        away();
        REQUIRE(workspace.close_panel("project_settings"));
        REQUIRE(workspace.show_panel("inspector"));
        frames(2);
        // A text field's text selected: a field with text, activated from the keyboard, selects all of it.
        u32 field = 0;
        for (const kit::record_item &item : kit.record().items()) {
            if (field == 0 && item.kind == kit::widget_kind::TEXT_FIELD && !kit.record().text_of(item).empty() &&
              item.has(kit::item_state_flags::VISIBLE) && !item.has(kit::item_state_flags::DISABLED)) {
                field = item.id;
            }
        }
        REQUIRE(field != 0);
        ImGui::ActivateItemByID(field);
        ImGui::GetCurrentContext()->NavNextActivateFlags = ImGuiActivateFlags_PreferInput;
        frames(3);
        kit_test::key(ImGuiKey_Escape, true);
        frames(1);
        kit_test::key(ImGuiKey_Escape, false);
        frames(1);
        // A modal dialog up, then closed.
        modal = true;
        frames(3);
        modal = false;
        frames(2);
        // A floating panel (the Theme editor floats in a node of its own) and its resize grip under the pointer, held.
        REQUIRE(workspace.show_panel(theme_editor_panel::REGISTRY_NAME));
        frames(3);
        const ImGuiWindow *themes = window_of(theme_editor_panel::REGISTRY_NAME);
        const ImGuiWindow *host = themes->RootWindowDockTree != nullptr ? themes->RootWindowDockTree : themes;
        const math::vec2 corner(host->Pos.x + host->Size.x - 3.0f, host->Pos.y + host->Size.y - 3.0f);
        pointer(corner, false, 30);
        pointer(corner, true, 3);
        pointer(corner, false, 2);
        away();
        // Its right border under the pointer past its delay, then held.
        const math::vec2 border(host->Pos.x + host->Size.x - 1.0f, host->Pos.y + host->Size.y * 0.5f);
        pointer(border, false, 30);
        pointer(border, true, 3);
        pointer(border, false, 2);
        away();
        // The legacy module panel's stock widgets: shown, its window focused by a click and the keyboard's cursor put
        // on its first item by Tab; then its drag source carried onto its drop target.
        REQUIRE(workspace.show_panel(editor_test::UI_PLUGIN_LEGACY_PANEL));
        frames(3);
        const ImGuiWindow *legacy = window_of(editor_test::UI_PLUGIN_LEGACY_PANEL);
        const math::vec2 inside(legacy->InnerRect.Max.x - 8.0f, legacy->InnerRect.Max.y - 8.0f);
        pointer(inside, true, 1);
        pointer(inside, false, 1);
        kit_test::key(ImGuiKey_Tab, true);
        frames(1);
        kit_test::key(ImGuiKey_Tab, false);
        frames(2);
        REQUIRE(plugin.dragSourceCentre.x > 0.0f);
        REQUIRE(plugin.dropTargetCentre.x > 0.0f);
        pointer(plugin.dragSourceCentre, false, 2);
        pointer(plugin.dragSourceCentre, true, 2);
        pointer(plugin.dragSourceCentre + math::vec2(0.0f, 12.0f), true, 2);
        pointer(plugin.dropTargetCentre, true, 3);
        pointer(plugin.dropTargetCentre, false, 2);
        away();
        // The legacy module panel's content run past its height: ImGui's own scrollbar beside it, its track in
        // ScrollbarBg (the kit's views and flush bodies draw an overlay grab alone, the start screen ImGui's own).
        plugin.legacyStockButtons = 80;
        frames(3);
        REQUIRE(window_of(editor_test::UI_PLUGIN_LEGACY_PANEL)->ScrollbarY);
        plugin.legacyStockButtons = 1;
        frames(2);
        // A dock tab dragged out of its bar and over another node: the docking preview and its drop boxes.
        const ImGuiWindow *history = window_of("history");
        const ImRect historyTab = history->DC.DockTabItemRect;
        REQUIRE(historyTab.GetWidth() > 0.0f);
        const math::vec2 from(historyTab.GetCenter().x, historyTab.GetCenter().y);
        pointer(from, false, 2);
        pointer(from, true, 2);
        pointer(from + math::vec2(0.0f, -60.0f), true, 3);
        const ImGuiWindow *hierarchy = window_of("hierarchy");
        const math::vec2 over(hierarchy->Pos.x + hierarchy->Size.x * 0.5f, hierarchy->Pos.y + hierarchy->Size.y * 0.5f);
        pointer(over, true, 4);

        for (const kit::stock_colour *entry : primitives) {
            CAPTURE(entry->name);
            CHECK(seen.count(entry->index) == 1);
        }
        kit_test::key(ImGuiKey_Escape, true);
        frames(1);
        kit_test::key(ImGuiKey_Escape, false);
        pointer(over, false, 2);
    }
#endif
}
