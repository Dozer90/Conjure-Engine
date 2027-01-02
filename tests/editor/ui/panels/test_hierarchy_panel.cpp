#include "conjure/testing/doctest.h"

#include "conjure/testing/allocation_scope.h"
#include "conjure/testing/log_capture.h"
#include "conjure/testing/temp_directory.h"

#include "editor_test_support.h"

#include "kit/support/kit_test_support.h"
#include "ui/draw_test_support.h"
#include "ui/panel_test_support.h"

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    #include "editor/core/document_scripts.h"
#endif
#include "editor/core/prefab_view.h"
#include "editor/kit/edit_session.h"
#include "editor/ui/panels/asset_placement.h"

#include "conjure/assets/asset_database.h"
#include "conjure/assets/asset_manager.h"
#include "conjure/assets/asset_types.h"
#include "conjure/core/json/document.h"
#include "conjure/core/log.h"
#include "conjure/core/math.h"
#include "conjure/core/string_id.h"
#include "conjure/core/uuid.h"
#include "conjure/core/vfs/file_system.h"
#include "conjure/ecs/component_registry.h"
#include "conjure/ecs/world.h"
#include "conjure/editor/background_imports.h"
#include "conjure/editor/command_registry.h"
#include "conjure/editor/editor_context.h"
#include "conjure/editor/event_broadcaster.h"
#include "conjure/editor/kit/kit_context.h"
#include "conjure/editor/kit/record.h"
#include "conjure/editor/kit/views.h"
#include "conjure/editor/kit/widget.h"
#include "conjure/editor/play_controller.h"
#include "conjure/editor/selection_set.h"
#include "conjure/editor/theme.h"
#include "conjure/editor/theme_library.h"
#include "conjure/editor/ui/imgui_frame_scope.h"
#include "conjure/editor/ui/panels/hierarchy_panel.h"
#include "conjure/editor/undo_stack.h"
#include "conjure/engine/engine_context.h"
#include "conjure/scene/components.h"
#include "conjure/scene/hierarchy.h"
#include "conjure/scene/scene.h"

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    #include "box_test_support.h"
    #include "conjure/renderer/components.h"
#endif

#include <imgui.h>
#include <imgui_internal.h>

#include <array>
#include <cmath>
#include <format>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// hierarchy_panel.h: the scene tree drawn with the widget kit (04b 3.16.3, 3.16.11 phase 3) from hierarchy_cache
// against the null rhi: the scene's heading row and the entities' rows, selection by the pointer and the keyboard,
// reparenting by drag and drop, the context menu, inline rename, the filter, the play-mode pins and dots, the footer,
// the budget of 3.16.10 and the enforcement sweep (zero canary vertices, zero stock items).

using namespace conjure;
using namespace conjure::editor;
using namespace conjure::editor::ui;

namespace {
    ecs::entity entity_of(editor_test::headless_editor &editor, const std::string &guid) {
        return editor.scene().find_guid(*core::uuid::parse(guid));
    }

    /// <summary>
    /// update() and one kit frame of the panel in a window pinned at the origin, 400 x 600.
    /// </summary>
    void draw(
      editor_test::headless_editor &editor,
      hierarchy_panel &panel,
      imgui_frame_scope &scope,
      f32 left = 0.0f
    ) {
        panel.update(editor.context());
        scope.begin_frame();
        {
            const editor_test::kit_frame kitFrame(editor.context());
            ImGui::SetNextWindowPos(ImVec2(left, 0.0f), ImGuiCond_Always);
            ImGui::SetNextWindowSize(ImVec2(400.0f, 600.0f), ImGuiCond_Always);
            panel.draw(editor.context());
        }
        scope.end_frame();
    }

    void frames(editor_test::headless_editor &editor, hierarchy_panel &panel, imgui_frame_scope &scope, int count) {
        for (int frame = 0; frame < count; ++frame) {
            draw(editor, panel, scope);
        }
    }

    [[nodiscard]] const kit::frame_record &record() {
        REQUIRE(kit::current() != nullptr);
        return kit::current()->record();
    }

    /// <summary>
    /// The last frame's tree row whose recorded text is 'name' or starts with it and a space (a badge or a count
    /// follows the name); nullptr when none.
    /// </summary>
    [[nodiscard]] const kit::record_item *row_named(std::string_view name) {
        for (const kit::record_item &item : record().items()) {
            if (item.kind != kit::widget_kind::TREE_ROW) {
                continue;
            }
            const std::string_view text = record().text_of(item);
            const bool starts = text.size() > name.size() && text.substr(0, name.size()) == name &&
              text[name.size()] == ' ';
            if (text == name || starts) {
                return &item;
            }
        }
        return nullptr;
    }

    /// <summary>
    /// How far the Hierarchy panel's body begins from its window's inner edge: 0 without window padding
    /// (kit::panel_shell::set_flush).
    /// </summary>
    [[nodiscard]] f32 body_inset() {
        const ImGuiWindow *content = editor_test::find_window_containing("Hierarchy/##panel_content");
        REQUIRE(content != nullptr);
        REQUIRE(content->ParentWindow != nullptr);
        return content->Pos.x - content->ParentWindow->InnerRect.Min.x;
    }

    [[nodiscard]] const kit::record_item &row_of(std::string_view name) {
        const kit::record_item *item = row_named(name);
        REQUIRE_MESSAGE(item != nullptr, name);
        return *item;
    }

    /// <summary>
    /// A point on a row's name (past its chevron and icon), at its middle, or a quarter from its top or bottom.
    /// </summary>
    [[nodiscard]] math::vec2 row_point(std::string_view name) {
        const kit::rect &bounds = row_of(name).bounds;
        return math::vec2(bounds.min.x + 150.0f, bounds.centre().y);
    }

    [[nodiscard]] math::vec2 row_top(std::string_view name) {
        const kit::rect &bounds = row_of(name).bounds;
        return math::vec2(bounds.min.x + 150.0f, bounds.min.y + 2.0f);
    }

    [[nodiscard]] math::vec2 row_bottom(std::string_view name) {
        const kit::rect &bounds = row_of(name).bounds;
        return math::vec2(bounds.min.x + 150.0f, bounds.max.y - 2.0f);
    }

    /// <summary>
    /// The tree's child window, found by the view's record item.
    /// </summary>
    [[nodiscard]] ImGuiWindow *tree_window() {
        const kit::record_item *item = record().find(hierarchy_panel::TREE_KEY);
        REQUIRE(item != nullptr);
        for (ImGuiWindow *window : ImGui::GetCurrentContext()->Windows) {
            if (window->ChildId == item->id && (window->Flags & ImGuiWindowFlags_ChildWindow) != 0) {
                return window;
            }
        }
        FAIL("the tree's window is missing");
        return nullptr;
    }

    [[nodiscard]] ImU32 packed(const theme_colour &colour) noexcept {
        return IM_COL32(colour.r, colour.g, colour.b, colour.a);
    }

    /// <summary>
    /// The vertices of the tree's draw list in exactly this colour inside 'area'; glyphs only (those that sample the
    /// font atlas, not its white pixel) with 'text'.
    /// </summary>
    [[nodiscard]] usize vertices_in(const theme_colour &colour, const kit::rect &area, bool text = false) {
        const ImU32 wanted = packed(colour);
        const ImVec2 white = ImGui::GetIO().Fonts->TexUvWhitePixel;
        usize count = 0;
        for (const ImDrawVert &vertex : tree_window()->DrawList->VtxBuffer) {
            const bool inside = vertex.pos.x >= area.min.x && vertex.pos.x <= area.max.x &&
              vertex.pos.y >= area.min.y && vertex.pos.y <= area.max.y;
            const bool glyph = vertex.uv.x != white.x || vertex.uv.y != white.y;
            if (vertex.col == wanted && inside && (!text || glyph)) {
                ++count;
            }
        }
        return count;
    }

    [[nodiscard]] theme_colour token(kit::colour_token which) {
        return kit::current()->tokens().colour(which);
    }

    /// <summary>
    /// Where the vertices of the tree's draw list in exactly this colour inside 'area' lie; nullopt when none do.
    /// </summary>
    [[nodiscard]] std::optional<kit::rect> drawn_in(const theme_colour &colour, const kit::rect &area) {
        const ImU32 wanted = packed(colour);
        std::optional<kit::rect> found = std::nullopt;
        for (const ImDrawVert &vertex : tree_window()->DrawList->VtxBuffer) {
            const bool inside = vertex.pos.x >= area.min.x && vertex.pos.x <= area.max.x &&
              vertex.pos.y >= area.min.y && vertex.pos.y <= area.max.y;
            if (vertex.col != wanted || !inside) {
                continue;
            }
            const math::vec2 at(vertex.pos.x, vertex.pos.y);
            if (!found.has_value()) {
                found = kit::rect{at, at};
                continue;
            }
            found->min = math::vec2(std::min(found->min.x, at.x), std::min(found->min.y, at.y));
            found->max = math::vec2(std::max(found->max.x, at.x), std::max(found->max.y, at.y));
        }
        return found;
    }

    /// <summary>
    /// The pin's and the dot's columns of a row in play (kit::tree_row::markers): the same on every row, whatever it
    /// shows, so a row with neither part tells where they go.
    /// </summary>
    [[nodiscard]] kit::tree_row_parts marker_columns(const kit::rect &bounds) {
        kit::tree_row probe = {};
        probe.markers = true;
        return kit::arrange_tree_row(probe, bounds, kit::current()->metrics(), kit::current()->tokens());
    }

    /// <summary>
    /// True when what is drawn in 'colour' inside 'row' lies inside 'column' (one pixel of anti-aliasing either side).
    /// </summary>
    [[nodiscard]] bool drawn_inside(const theme_colour &colour, const kit::rect &row, const kit::rect &column) {
        const std::optional<kit::rect> drawn = drawn_in(colour, row);
        return drawn.has_value() && drawn->min.x >= column.min.x - 1.0f && drawn->max.x <= column.max.x + 1.0f;
    }

    /// <summary>
    /// A left click at a point: a frame hovering it, the button down, then up.
    /// </summary>
    void click(
      editor_test::headless_editor &editor,
      hierarchy_panel &panel,
      imgui_frame_scope &scope,
      const math::vec2 &point
    ) {
        scope.set_mouse(point, false);
        draw(editor, panel, scope);
        scope.set_mouse(point, true);
        draw(editor, panel, scope);
        scope.set_mouse(point, false);
        draw(editor, panel, scope);
        // ImGui's double-click time passes, so the next click is a single one.
        frames(editor, panel, scope, 20);
    }

    void right_click(
      editor_test::headless_editor &editor,
      hierarchy_panel &panel,
      imgui_frame_scope &scope,
      const math::vec2 &point
    ) {
        scope.set_mouse(point, false);
        draw(editor, panel, scope);
        ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Right, true);
        draw(editor, panel, scope);
        ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Right, false);
        draw(editor, panel, scope);
        draw(editor, panel, scope);
    }

    /// <summary>
    /// A row dragged from one point to another and let go there.
    /// </summary>
    void drag(
      editor_test::headless_editor &editor,
      hierarchy_panel &panel,
      imgui_frame_scope &scope,
      const math::vec2 &from,
      const math::vec2 &to
    ) {
        scope.set_mouse(from, false);
        draw(editor, panel, scope);
        scope.set_mouse(from, true);
        draw(editor, panel, scope);
        scope.set_mouse(from + math::vec2(0.0f, 12.0f), true);
        draw(editor, panel, scope);
        scope.set_mouse(to, true);
        frames(editor, panel, scope, 2);
        scope.set_mouse(to, false);
        frames(editor, panel, scope, 2);
        frames(editor, panel, scope, 20);
    }

    /// <summary>
    /// A key going down in one frame and up in the next.
    /// </summary>
    void press(
      editor_test::headless_editor &editor,
      hierarchy_panel &panel,
      imgui_frame_scope &scope,
      ImGuiKey key
    ) {
        ImGui::GetIO().AddKeyEvent(key, true);
        draw(editor, panel, scope);
        ImGui::GetIO().AddKeyEvent(key, false);
        draw(editor, panel, scope);
    }

    /// <summary>
    /// Presses a recorded control by id (keyboard navigation's way): activated now, pressed in the next frame.
    /// </summary>
    void choose(
      editor_test::headless_editor &editor,
      hierarchy_panel &panel,
      imgui_frame_scope &scope,
      std::string_view key
    ) {
        const kit::record_item *item = record().find(key);
        REQUIRE_MESSAGE(item != nullptr, key);
        // The pointer goes there first, as a hand on the mouse does. Left on another row of the same menu, it closes
        // the submenu this opens.
        const u32 id = item->id;
        scope.set_mouse(item->bounds.centre(), false);
        draw(editor, panel, scope);
        ImGui::ActivateItemByID(id);
        frames(editor, panel, scope, 2);
    }

    /// <summary>
    /// The modifier that sets io.KeyCtrl: with macOS behaviours on, AddKeyEvent swaps Ctrl and Super.
    /// </summary>
    [[nodiscard]] ImGuiKey ctrl_modifier() {
        return ImGui::GetIO().ConfigMacOSXBehaviors ? ImGuiMod_Super : ImGuiMod_Ctrl;
    }

    void select(editor_test::headless_editor &editor, const std::string &guid) {
        (void) editor.ok("selection.set", core::json::object({{"entities", core::json::array({guid})}}));
    }

    /// <summary>
    /// The names of the scene's roots in order.
    /// </summary>
    [[nodiscard]] std::vector<std::string> root_names(editor_test::headless_editor &editor) {
        std::vector<std::string> names = {};
        for (const scene::root_entry &root : editor.scene().roots()) {
            names.emplace_back(editor.scene().name_of(root.entity).view());
        }
        return names;
    }

    /// <summary>
    /// The ImGui id of a kit field of the last frame: its record item, keyed by its hidden label "##key".
    /// </summary>
    [[nodiscard]] u32 field_of(std::string_view key) {
        const kit::record_item *item = record().find("##" + std::string(key));
        REQUIRE_MESSAGE(item != nullptr, key);
        return item->id;
    }

    [[nodiscard]] bool label_shown(std::string_view text) {
        for (const kit::record_item &item : record().items()) {
            if (item.kind == kit::widget_kind::LABEL && record().text_of(item) == text) {
                return true;
            }
        }
        return false;
    }
}

TEST_SUITE("editor/ui/panels/hierarchy_panel") {

    TEST_CASE("hierarchy_panel - constructs open with an empty cache") {
        hierarchy_panel panel = {};
        CHECK(panel.title() == "Hierarchy");
        CHECK(panel.is_open());
        CHECK(panel.rows_drawn() == 0);
        CHECK(panel.cache().rows().empty());
        CHECK_FALSE(panel.is_renaming());
        CHECK(panel.scene_expanded());
    }

    TEST_CASE("hierarchy_panel - draws the rows of the scene under its heading row and reflects the selection") {
        editor_test::headless_editor editor = {};
        const std::string root = editor.create_entity("Root");
        (void) editor.create_entity("Child", root);
        (void) editor.create_entity("Other");
        (void) editor.ok("selection.set", core::json::object({{"entities", core::json::array({root})}}));
        hierarchy_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 2000.0f));
        editor_test::ui_kit uiKit;
        // The first frame lays the window out; the rows are clipped to the second frame's region.
        frames(editor, panel, scope, 2);
        // The scene's own row, then Root (collapsed) and Other.
        CHECK(panel.rows_drawn() == 3);
        CHECK(has_flag(panel.cache().rows()[0].flags, hierarchy_row_flags::SELECTED));
        CHECK(row_of("Root").fill == kit::colour_token::ACCENT_SOFT);
        CHECK(row_of("Other").fill == kit::colour_token::CLEAR);
        panel.cache().set_expanded(editor.scene(), entity_of(editor, root), true);
        draw(editor, panel, scope);
        CHECK(panel.rows_drawn() == 4);
        CHECK(row_of("Child").fill == kit::colour_token::CLEAR);
        // A selection made elsewhere shows on the rows drawn next, without a rebuild of the rows.
        const u32 rebuilds = panel.cache().rebuild_count();
        (void) editor.ok("selection.clear");
        draw(editor, panel, scope);
        CHECK_FALSE(has_flag(panel.cache().rows()[0].flags, hierarchy_row_flags::SELECTED));
        CHECK(row_of("Root").fill == kit::colour_token::CLEAR);
        CHECK(panel.cache().rebuild_count() == rebuilds);
    }

    TEST_CASE("hierarchy_panel - without a scene it draws an empty state and no rows") {
        editor_test::headless_editor_options options = {};
        options.withScene = false;
        editor_test::headless_editor editor(options);
        hierarchy_panel panel = {};
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        CHECK(panel.rows_drawn() == 0);
        const kit::record_item *empty = record().find(hierarchy_panel::NO_SCENE_KEY);
        REQUIRE(empty != nullptr);
        CHECK(empty->kind == kit::widget_kind::EMPTY_STATE);
        CHECK(record().text_of(*empty) == "No scene open");
        CHECK(record().find(hierarchy_panel::TREE_KEY) == nullptr);
    }

    TEST_CASE("hierarchy_panel - its header's add action creates an entity under the primary selection, or a root") {
        editor_test::headless_editor editor = {};
        hierarchy_panel panel = {};
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        // Drawn on its own the panel has no dock chrome: the header action is an icon button at the top of its body.
        frames(editor, panel, scope, 2);
        const kit::record_item *add = uiKit.kit().record().find(hierarchy_panel::ADD_KEY);
        REQUIRE(add != nullptr);
        CHECK(add->kind == kit::widget_kind::ICON_BUTTON);
        CHECK(uiKit.kit().record().text_of(*add) == "Add an entity");
        CHECK_FALSE(add->has(kit::item_state_flags::DISABLED));
        const ImGuiID addId = add->id;

        const std::string parent = editor.create_entity("Parent");
        select(editor, parent);
        const u32 before = editor.context().world().entity_count();
        ImGui::ActivateItemByID(addId);
        frames(editor, panel, scope, 2);
        CHECK(editor.context().world().entity_count() == before);
        std::vector<std::string> choices = {};
        for (const auto &row : record().items()) {
            if (row.kind == kit::widget_kind::MENU_ITEM || row.kind == kit::widget_kind::MENU) {
                choices.emplace_back(record().text_of(row));
            }
        }
        CHECK(choices == std::vector<std::string>{"Empty", "Shape", "Light", "Camera", "Sprite", "Sound"});
        choose(editor, panel, scope, "empty");
        CHECK(editor.context().world().entity_count() == before + 1);
        const auto children = editor.scene().tree().children_of(entity_of(editor, parent));
        REQUIRE(children.size() == 1);
        CHECK(editor.context().selection().contains(children.front()));
        REQUIRE(panel.cache().find_row(children.front()).has_value());

        // Without a selection, at the root.
        (void) editor.ok("selection.clear");
        const usize roots = editor.scene().roots().size();
        ImGui::ActivateItemByID(addId);
        frames(editor, panel, scope, 2);
        choose(editor, panel, scope, "empty");
        CHECK(editor.context().world().entity_count() == before + 2);
        CHECK(editor.scene().roots().size() == roots + 1);
        CHECK(editor.context().selection().contains(editor.scene().roots().back().entity));
    }

    TEST_CASE("regression - #489 the Hierarchy identifies the open scene file and its path") {
        editor_test::headless_editor_options options = {};
        options.withScene = false;
        editor_test::headless_editor editor(options);
        (void) editor.ok("scene.new", core::json::object({{"name", "Draft"}}));
        (void) editor.create_entity("Row");
        hierarchy_panel panel = {};
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        SUBCASE("an unsaved scene uses its own name") {
            CHECK(row_named("Draft") != nullptr);
        }
        (void) editor.ok("scene.save_as", core::json::object({{"path", "scenes/boss"}}));
        REQUIRE(editor.scene().name() == "Draft");
        frames(editor, panel, scope, 2);
        SUBCASE("Save As replaces the displayed name") {
            CHECK(row_named("boss") != nullptr);
            CHECK(row_named("Draft") == nullptr);
        }
        SUBCASE("the tooltip gives the path relative to the project") {
            scope.set_mouse(row_point("boss"), false);
            frames(editor, panel, scope, 40);
            CHECK(label_shown("assets/scenes/boss.scene.json"));
        }
        SUBCASE("reopening keeps the file name") {
            (void) editor.ok("scene.close");
            (void) editor.ok("scene.open", core::json::object({{"path", "scenes/boss"}}));
            frames(editor, panel, scope, 2);
            CHECK(editor.scene().name() == "Draft");
            CHECK(row_named("boss") != nullptr);
        }
    }

    TEST_CASE("regression - #489 the Create menu aligns its right edge with Hierarchy Add") {
        editor_test::headless_editor editor = {};
        hierarchy_panel panel = {};
        imgui_frame_scope scope(math::vec2(1000.0f, 700.0f));
        editor_test::ui_kit uiKit;
        // Undocked, the button stands at the panel's left edge: the panel lies far enough in for the menu to reach
        // left of it.
        constexpr f32 LEFT = 500.0f;
        draw(editor, panel, scope, LEFT);
        draw(editor, panel, scope, LEFT);
        ImGui::ActivateItemByID(CONJURE_REQUIRE_NOT_NULL(record().find(hierarchy_panel::ADD_KEY)).id);
        for (int frame = 0; frame < 4; ++frame) {
            draw(editor, panel, scope, LEFT);
        }
        const auto &button = CONJURE_REQUIRE_NOT_NULL(record().find(hierarchy_panel::ADD_KEY));
        const auto &popups = ImGui::GetCurrentContext()->OpenPopupStack;
        REQUIRE_FALSE(popups.empty());
        const auto &menu = CONJURE_REQUIRE_NOT_NULL(popups.front().Window);
        CHECK(menu.Size.x > button.bounds.width());
        CHECK(menu.Pos.x + menu.Size.x == doctest::Approx(button.bounds.max.x));
        CHECK(menu.Pos.y >= button.bounds.max.y);
    }

    TEST_CASE("regression - #489 the Create popup ends with the scene or Play state it opened in") {
        editor_test::headless_editor editor = {};
        hierarchy_panel panel = {};
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        choose(editor, panel, scope, hierarchy_panel::ADD_KEY);
        REQUIRE(record().find("empty") != nullptr);
        const auto stale = record().find("empty")->id;
        SUBCASE("Play starts") {
            (void) editor.ok("play.start");
        }
        SUBCASE("the scene changes") {
            (void) editor.ok("scene.close", core::json::object({{"discard", true}}));
        }
        const u32 before = editor.context().world().entity_count();
        ImGui::ActivateItemByID(stale);
        frames(editor, panel, scope, 2);
        CHECK(record().find("empty") == nullptr);
        CHECK(editor.context().world().entity_count() == before);
        if (!editor.context().play().is_editing()) {
            (void) editor.ok("play.stop");
        }
    }

    TEST_CASE("regression - #282 Hierarchy Add selects a new root when the parent disappears during Play") {
        editor_test::headless_editor editor = {};
        const std::string other = editor.create_entity("Other");
        const std::string parent = editor.create_entity("Parent");
        select(editor, parent);
        (void) editor.ok("play.start");
        hierarchy_panel panel = {};
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        selection_set &selection = editor.context().selection();
        SUBCASE("the game destroys the primary outside the editor's commands") {
            CONJURE_REQUIRE_OK(editor.scene().destroy_now(entity_of(editor, parent)));
            REQUIRE(selection.primary().to_string() == parent);
        }
        SUBCASE("a surviving selection must not silently become the parent") {
            (void) editor.ok("selection.set", core::json::object({{"entities", core::json::array({other, parent})}}));
            CONJURE_REQUIRE_OK(editor.scene().destroy_now(entity_of(editor, parent)));
            REQUIRE(selection.primary().to_string() == parent);
            REQUIRE(selection.size() == 2);
        }
        SUBCASE("an editor delete has already cleared the selection") {
            (void) editor.ok("entity.destroy", core::json::object({{"entity", parent}}));
            REQUIRE(selection.empty());
        }
        SUBCASE("a live primary still gets a child") {
            choose(editor, panel, scope, hierarchy_panel::ADD_KEY);
            choose(editor, panel, scope, "empty");
            CHECK(editor.scene().tree().children_of(entity_of(editor, parent)).size() == 1);
            CHECK(editor.scene().roots().size() == 2);
            (void) editor.ok("play.stop");
            CHECK(editor.scene().tree().children_of(entity_of(editor, parent)).empty());
            return;
        }
        const testing::log_capture logs;
        choose(editor, panel, scope, hierarchy_panel::ADD_KEY);
        choose(editor, panel, scope, "empty");
        CHECK_FALSE(logs.contains(core::log_level::WARN, "ui: entity.create failed"));
        REQUIRE(editor.scene().roots().size() == 2);
        REQUIRE(selection.size() == 1);
        const core::uuid added = selection.primary();
        const ecs::entity root = editor.scene().find_guid(added);
        REQUIRE_FALSE(root.is_null());
        CHECK(editor.scene().name_of(root).view() == "Entity");
        CHECK(editor.scene().tree().parent_of(root).is_null());
        CHECK(selection.contains(root));
        const auto row = panel.cache().find_row(root);
        REQUIRE(row.has_value());
        CHECK(has_flag(panel.cache().rows()[*row].flags, hierarchy_row_flags::SELECTED));
        (void) editor.ok("play.stop");
        CHECK(editor.scene().find_guid(added).is_null());
        CHECK_FALSE(entity_of(editor, parent).is_null());
        CHECK(selection.primary().to_string() == parent);
    }

    TEST_CASE("regression - #282 Hierarchy Delete targets only live members of the selection") {
        editor_test::headless_editor editor = {};
        const std::string live = editor.create_entity("Live");
        const std::string gone = editor.create_entity("Gone");
        const std::string other = editor.create_entity("Other");
        (void) editor.ok("play.start");
        hierarchy_panel panel = {};
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        click(editor, panel, scope, row_point("Live"));
        (void) editor.ok("selection.set", core::json::object({{"entities", core::json::array({live, gone})}}));
        const ecs::entity old = entity_of(editor, gone);
        const testing::log_capture logs;
        // Reach every sibling SUBCASE so doctest can schedule it, even when this path has its own checks.
        bool checkLiveDeletion = true;
        SUBCASE("the tree has the keyboard") {
            CONJURE_REQUIRE_OK(editor.scene().destroy_now(old));
            press(editor, panel, scope, ImGuiKey_Delete);
        }
        SUBCASE("the game destroys another selected object while the menu is open") {
            right_click(editor, panel, scope, row_point("Live"));
            REQUIRE(editor.context().selection().size() == 2);
            CONJURE_REQUIRE_OK(editor.scene().destroy_now(old));
            choose(editor, panel, scope, "delete");
        }
        SUBCASE("the menu keeps its row as the fallback for an explicitly cleared selection") {
            right_click(editor, panel, scope, row_point("Live"));
            (void) editor.ok("selection.clear");
            choose(editor, panel, scope, "delete");
            CHECK_FALSE(entity_of(editor, gone).is_null());
        }
        SUBCASE("a missing selection must not redirect Delete to another row") {
            right_click(editor, panel, scope, row_point("Live"));
            select(editor, gone);
            CONJURE_REQUIRE_OK(editor.scene().destroy_now(old));
            choose(editor, panel, scope, "delete");
            CHECK_FALSE(logs.contains(core::log_level::WARN, "ui: entity.destroy_many failed"));
            CHECK_FALSE(entity_of(editor, live).is_null());
            CHECK(editor.context().selection().empty());
            checkLiveDeletion = false;
        }
        SUBCASE("a stale primary alone gives neither Rename nor Delete a target") {
            select(editor, gone);
            CONJURE_REQUIRE_OK(editor.scene().destroy_now(old));
            press(editor, panel, scope, ImGuiKey_F2);
            CHECK_FALSE(panel.is_renaming());
            press(editor, panel, scope, ImGuiKey_Delete);
            CHECK_FALSE(logs.contains(core::log_level::WARN, "ui: entity.destroy_many failed"));
            CHECK_FALSE(entity_of(editor, live).is_null());
            CHECK(editor.context().selection().empty());
            checkLiveDeletion = false;
        }
        SUBCASE("right clicking a new object in a reused slot selects that object alone") {
            CONJURE_REQUIRE_OK(editor.scene().destroy_now(old));
            const std::string fresh = editor.create_entity("Fresh");
            REQUIRE(entity_of(editor, fresh).index == old.index);
            frames(editor, panel, scope, 2);
            right_click(editor, panel, scope, row_point("Fresh"));
            REQUIRE(editor.context().selection().primary().to_string() == fresh);
            choose(editor, panel, scope, "delete");
            CHECK(entity_of(editor, fresh).is_null());
            CHECK_FALSE(entity_of(editor, live).is_null());
            return;
        }
        if (!checkLiveDeletion) {
            return;
        }
        CHECK_FALSE(logs.contains(core::log_level::WARN, "ui: entity.destroy_many failed"));
        CHECK(entity_of(editor, live).is_null());
        CHECK_FALSE(entity_of(editor, other).is_null());
        CHECK(editor.context().selection().empty());
    }

    TEST_CASE("hierarchy_panel - without a scene its add action is disabled and adds nothing") {
        editor_test::headless_editor_options options = {};
        options.withScene = false;
        editor_test::headless_editor editor(options);
        hierarchy_panel panel = {};
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        const kit::record_item *add = uiKit.kit().record().find(hierarchy_panel::ADD_KEY);
        REQUIRE(add != nullptr);
        CHECK(add->has(kit::item_state_flags::DISABLED));
        const u32 before = editor.context().world().entity_count();
        const u32 warnings = editor.log().count(core::log_level::WARN);
        ImGui::ActivateItemByID(add->id);
        frames(editor, panel, scope, 2);
        CHECK(record().find("empty") == nullptr);
        CHECK(editor.context().world().entity_count() == before);
        // Nothing was sent: an entity.create without a scene would be refused with a WARN.
        CHECK(editor.log().count(core::log_level::WARN) == warnings);
    }

    TEST_CASE("regression - Delete while renaming an entity edits the name and destroys nothing") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Target");
        select(editor, guid);
        hierarchy_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 2000.0f));
        editor_test::ui_kit uiKit;
        draw(editor, panel, scope);
        panel.begin_rename(editor.context(), entity_of(editor, guid));
        REQUIRE(panel.is_renaming());
        // The field takes the keyboard on its first frame and holds it from the next.
        frames(editor, panel, scope, 3);
        REQUIRE(ImGui::GetActiveID() == field_of("rename"));
        press(editor, panel, scope, ImGuiKey_Delete);
        CHECK_FALSE(entity_of(editor, guid).is_null());
        REQUIRE(editor.context().selection().size() == 1);
        CHECK(editor.context().selection().primary().to_string() == guid);
        CHECK(panel.is_renaming());
    }

    TEST_CASE("regression - a renamed or disabled entity's row updates on the next draw") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Before");
        hierarchy_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 2000.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        REQUIRE(panel.cache().rows().size() == 1);
        CHECK(panel.cache().rows()[0].nameId.view() == "Before");
        (void) editor.ok("entity.rename", core::json::object({{"entity", guid}, {"name", "After"}}));
        (void) editor.ok("entity.set_enabled", core::json::object({{"entity", guid}, {"enabled", false}}));
        draw(editor, panel, scope);
        REQUIRE(panel.cache().rows().size() == 1);
        CHECK(panel.cache().rows()[0].nameId.view() == "After");
        CHECK(has_flag(panel.cache().rows()[0].flags, hierarchy_row_flags::DISABLED));
        CHECK(row_of("After").text == kit::colour_token::DIMMED_TEXT);
        // Under a filter a rename can change which rows match, so it rebuilds.
        panel.cache().set_filter("after");
        draw(editor, panel, scope);
        CHECK(panel.cache().rows().size() == 1);
        (void) editor.ok("entity.rename", core::json::object({{"entity", guid}, {"name", "Elsewhere"}}));
        draw(editor, panel, scope);
        CHECK(panel.cache().rows().empty());
    }

    TEST_CASE("hierarchy_panel - asset placement preserves a prefab's local transform on a row or at the root") {
        editor_test::headless_editor editor = {};
        const auto parent = editor.create_entity("Parent");
        const auto original = editor.create_entity("Lamp");
        (void) editor.ok("entity.set_transform", core::json::object({
          {"entity", parent}, {"position", core::json::array({20, 30, 40})},
        }));
        (void) editor.ok("entity.set_transform", core::json::object({
          {"entity", original}, {"position", core::json::array({2, -3, 4})},
          {"rotation", core::json::array({0, 1, 0, 0})}, {"scale", core::json::array({2, 3, 4})},
        }));
        const auto prefab = editor.ok("prefab.create", core::json::object({{"entity", original}, {"path", "lamp"}}));
        const auto id = prefab.root()["uuid"].as_string();
        const auto local = editor.scene().local_transform_of(entity_of(editor, original));
        REQUIRE(local.has_value());
        select(editor, parent);
        hierarchy_panel panel = {};
        imgui_frame_scope scope(math::vec2(1100.0f, 650.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        math::vec2 target = row_point("Parent");
        ecs::entity expectedParent = ecs::NULL_ENTITY;
        SUBCASE("the row of a translated parent") {
            expectedParent = entity_of(editor, parent);
        }
        SUBCASE("the scene heading") {
            target = row_point("test");
        }
        SUBCASE("empty space below the rows") {
            const auto &tree = CONJURE_REQUIRE_NOT_NULL(tree_window());
            target.y = tree.Pos.y + tree.Size.y - 20.0f;
            REQUIRE(target.y > row_of("Lamp").bounds.max.y);
        }
        const usize entries = editor.context().undo().size();
        editor_ui_test::drop_asset(editor, panel, scope, id, target, math::vec2(400.0f, 600.0f));
        REQUIRE(editor.context().undo().size() == entries + 1);
        REQUIRE(editor.context().selection().size() == 1);
        const auto guid = editor.context().selection().primary();
        CHECK(guid.to_string() != original);
        CHECK(guid.to_string() != parent);
        // The tree paints selection by entity. A guid in the Inspector alone leaves the new row unlit.
        const auto selected = panel.cache().find_row(editor.scene().find_guid(guid));
        REQUIRE(selected.has_value());
        CHECK(has_flag(panel.cache().rows()[*selected].flags, hierarchy_row_flags::SELECTED));
        const auto check_placement = [&]() {
            CHECK(editor.scene().world().entity_count() == 3);
            const auto placed = editor.scene().find_guid(guid);
            REQUIRE_FALSE(placed.is_null());
            CHECK(editor.scene().tree().parent_of(placed) == expectedParent);
            CHECK(editor.scene().local_transform_of(placed) == local);
            const auto *instance = editor.scene().world().get<scene::prefab_instance>(placed);
            CHECK(CONJURE_REQUIRE_NOT_NULL(instance).prefab.id().to_string() == id);
        };
        check_placement();
        (void) editor.ok("history.undo");
        CHECK(editor.scene().find_guid(guid).is_null());
        CHECK(editor.scene().world().entity_count() == 2);
        CHECK(editor.context().filesystem().exists("assets://lamp.prefab.json"));
        (void) editor.ok("history.redo");
        check_placement();
    }

    TEST_CASE("hierarchy_panel - asset placement follows a filtered row and uses the root when nothing matches") {
        editor_test::headless_editor editor = {};
        const auto original = editor.create_entity("Lamp");
        const auto prefab = editor.ok("prefab.create", core::json::object({{"entity", original}, {"path", "lamp"}}));
        const auto parent = editor.create_entity("Hall");
        hierarchy_panel panel = {};
        imgui_frame_scope scope(math::vec2(1100.0f, 650.0f));
        editor_test::ui_kit uiKit;
        math::vec2 point = {};
        ecs::entity expected = ecs::NULL_ENTITY;
        SUBCASE("the second entity is the first visible row") {
            panel.cache().set_filter("hall");
            frames(editor, panel, scope, 2);
            REQUIRE(row_named("Lamp") == nullptr);
            point = row_point("Hall");
            expected = entity_of(editor, parent);
        }
        SUBCASE("the empty state when the filter hides every row") {
            panel.cache().set_filter("kitchen");
            frames(editor, panel, scope, 2);
            const auto &empty = CONJURE_REQUIRE_NOT_NULL(record().find(hierarchy_panel::NO_MATCH_KEY));
            point = empty.bounds.centre();
        }
        const usize entries = editor.context().undo().size();
        const auto id = prefab.root()["uuid"].as_string();
        editor_ui_test::drop_asset(editor, panel, scope, id, point, math::vec2(400.0f, 600.0f));
        REQUIRE(editor.context().undo().size() == entries + 1);
        REQUIRE(editor.context().selection().size() == 1);
        const auto guid = editor.context().selection().primary();
        const auto placed = editor.scene().find_guid(guid);
        REQUIRE_FALSE(placed.is_null());
        CHECK(guid.to_string() != original);
        CHECK(editor.scene().tree().parent_of(placed) == expected);
        const auto *instance = editor.scene().world().get<scene::prefab_instance>(placed);
        CHECK(CONJURE_REQUIRE_NOT_NULL(instance).prefab.id().to_string() == id);
        frames(editor, panel, scope, 2);
        CHECK(panel.cache().filter().empty());
        CHECK(panel.cache().find_row(placed).has_value());
        (void) editor.ok("history.undo");
        CHECK(editor.scene().find_guid(guid).is_null());
    }

    TEST_CASE("hierarchy_panel - asset placement explains why a scene must be open") {
        editor_test::headless_editor editor = {};
        const auto original = editor.create_entity("Lamp");
        const auto prefab = editor.ok("prefab.create", core::json::object({{"entity", original}, {"path", "lamp"}}));
        (void) editor.ok("scene.close", core::json::object({{"discard", true}}));
        hierarchy_panel panel = {};
        imgui_frame_scope scope(math::vec2(1100.0f, 650.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        const auto point = CONJURE_REQUIRE_NOT_NULL(record().find(hierarchy_panel::NO_SCENE_KEY)).bounds.centre();
        const auto id = prefab.root()["uuid"].as_string();
        const usize entries = editor.context().undo().size();
        const testing::log_capture logs;
        editor_ui_test::drop_asset(editor, panel, scope, id, point, math::vec2(400.0f, 600.0f));
        CHECK(logs.contains(core::log_level::WARN, "open a scene before placing an asset"));
        CHECK_FALSE(editor.context().has_scene());
        CHECK(editor.context().undo().size() == entries);
    }

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    TEST_CASE("hierarchy_panel - script drops fill a mixed selection once or just the unselected row") {
        editor_test::headless_editor editor = {};
        auto &context = editor.context();
        const auto first = editor.create_entity("First");
        const auto second = editor.create_entity("Second");
        const auto third = editor.create_entity("Third");
        const auto fourth = editor.create_entity("Fourth");
        (void) editor.ok("script.create", core::json::object({{"name", "Flight"}}));
        const auto id = CONJURE_REQUIRE_NOT_NULL(context.asset_database()).find_by_path("assets://scripts/Flight.cs");
        REQUIRE(id.has_value());
        (void) editor.ok("script.attach", core::json::object({{"entity", first}, {"className", "Game.Flight"}}));
        (void) editor.ok("selection.set", core::json::object({
          {"entities", core::json::array({first, second, third})},
        }));
        hierarchy_panel panel = {};
        imgui_frame_scope scope(math::vec2(1100, 650));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        const auto primary = context.selection().primary();
        const auto steps = context.undo().size();
        const auto before = editor_test::capture_snapshot(editor);
        auto point = row_point("First");
        bool mixed = false;
        bool outside = false;
        SUBCASE("the hit row has it already") {
            mixed = true;
        }
        SUBCASE("an unselected row") {
            point = row_point("Fourth");
            outside = true;
        }
        SUBCASE("the space below the rows") {
            const auto &tree = CONJURE_REQUIRE_NOT_NULL(tree_window());
            point.y = tree.Pos.y + tree.Size.y - 20.0f;
        }
        const editor_test::info_log_scope lines;
        editor_ui_test::drop_asset(editor, panel, scope, id->to_string(), point, math::vec2(400, 600));
        CHECK(context.script_request() == nullptr);
        CHECK(context.selection().size() == 3);
        CHECK(context.selection().primary() == primary);
        CHECK(editor.log().contains("Attached Game.Flight to 2. 1 already had it.") == mixed);
        const auto has = [&](const std::string &object) {
            return editor::access::has_script(context, entity_of(editor, object),
              scripting::script_name_hash("Game.Flight"));
        };
        CHECK(has(first));
        CHECK(has(second) == mixed);
        CHECK(has(third) == mixed);
        CHECK(has(fourth) == outside);
        REQUIRE(context.undo().size() == steps + (mixed || outside ? 1 : 0));
        if (mixed || outside) {
            const auto after = editor_test::capture_snapshot(editor);
            (void) editor.ok("history.undo");
            CHECK(editor_test::capture_snapshot(editor) == before);
            (void) editor.ok("history.redo");
            CHECK(editor_test::capture_snapshot(editor) == after);
        }
    }

    TEST_CASE("hierarchy_panel - a dropped script uses only the open prefab and its Undo") {
        editor_test::headless_editor editor = {};
        auto &context = editor.context();
        const auto root = editor.create_entity("Runner");
        const auto source = editor.ok("prefab.create", core::json::object({{"entity", root}, {"path", "Runner"}}));
        (void) editor.ok("script.create", core::json::object({{"name", "Flight"}}));
        const auto id = CONJURE_REQUIRE_NOT_NULL(context.asset_database()).find_by_path("assets://scripts/Flight.cs");
        REQUIRE(id.has_value());
        const auto steps = context.undo().size();
        CONJURE_REQUIRE_OK(context.open_prefab(core::uuid::parse(source.root()["uuid"].as_string()).value()));
        auto &view = CONJURE_REQUIRE_NOT_NULL(context.viewed_prefab());
        const auto flight = scripting::script_name_hash("Game.Flight");
        {
            const prefab_target target(context, view.address());
            REQUIRE(static_cast<bool>(target));
            hierarchy_panel panel = {};
            imgui_frame_scope scope(math::vec2(1100, 650));
            editor_test::ui_kit uiKit;
            frames(editor, panel, scope, 2);
            editor_ui_test::drop_asset(editor, panel, scope, id->to_string(), row_point("Runner"),
              math::vec2(400, 600));
            REQUIRE(view.history.size() == 1);
            CHECK(editor::access::has_script(context, view.root, flight));
        }
        {
            const prefab_target target(context, view.address());
            CONJURE_REQUIRE_OK(context.dispatcher().execute({"history.undo", core::json::document::object()}));
            CHECK_FALSE(editor::access::has_script(context, view.root, flight));
        }
        context.leave_prefab();
        CHECK(context.undo().size() == steps);
        CHECK_FALSE(editor::access::has_script(context, entity_of(editor, root), flight));
    }
#endif

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    TEST_CASE("hierarchy_panel - a material on a row goes on every part, and only on what can hold one (#548)") {
        editor_test::headless_editor editor = {};
        auto &context = editor.context();
        auto mesh = testing::sign_mesh();
        assets::asset_slot slot = {};
        const auto sign = editor.create_entity("Sign");
        testing::show_mesh(editor, sign, slot, mesh);
        const auto rope = editor.create_entity("Rope");
        (void) editor.ok("component.add", core::json::object({{"entity", rope}, {"type", "line"}}));
        (void) editor.create_entity("Empty");
        const auto stone = editor.ok("asset.create_material", core::json::object({{"path", "materials/stone"}}));
        const std::string id(stone.root()["uuid"].as_string());
        hierarchy_panel panel = {};
        imgui_frame_scope scope(math::vec2(1100, 650));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        const auto steps = context.undo().size();
        const auto before = editor_test::capture_snapshot(editor);
        const auto entities = context.world().entity_count();
        const auto drop = [&](math::vec2 point) {
            editor_ui_test::drop_asset(editor, panel, scope, id, point, math::vec2(400, 600));
        };
        drop(row_point("Sign"));
        for (u32 index = 0; index < 4; ++index) {
            CAPTURE(index);
            // The sign draws with the slots 0 and 2.
            const auto path = std::format("mesh_renderer.materials[{}]", index);
            CHECK((testing::held_by(editor, sign, path) == id) == (index % 2 == 0));
        }
        CHECK(context.undo().size() == steps + 1);
        drop(row_point("Rope"));
        CHECK(testing::held_by(editor, rope, "line.material") == id);
        CHECK(context.undo().size() == steps + 2);
        // No model: the Console says why nothing happened. Below the rows there is nothing to say.
        drop(row_point("Empty"));
        CHECK(editor.log().contains("'Empty' has no model of its own"));
        const auto &tree = CONJURE_REQUIRE_NOT_NULL(tree_window());
        drop(math::vec2(row_point("Sign").x, tree.Pos.y + tree.Size.y - 20.0f));
        CHECK(context.undo().size() == steps + 2);
        CHECK(context.world().entity_count() == entities);
        (void) editor.ok("history.undo");
        (void) editor.ok("history.undo");
        CHECK(editor_test::capture_snapshot(editor) == before);
    }

    TEST_CASE("hierarchy_panel - a sheet on a row selects one natural first cell in Edit or Play") {
        editor_test::headless_editor editor = {};
        auto &context = editor.context();
        const auto parent = editor.create_entity("Room");
        (void) editor.ok("entity.set_transform", core::json::object({
          {"entity", parent}, {"position", core::json::array({20, 30, 40})},
        }));
        CONJURE_REQUIRE_OK(context.filesystem().write_file("assets://Runner.png", editor_test::tiny_png_bytes()));
        const auto sheet = core::json::object({{"x", 2}, {"names", core::json::array({"First", "Second"})}});
        const auto settings = core::json::object({{"pixelsPerUnit", 4}, {"filter", "point"}, {"spriteSheet", sheet}});
        const auto imported = editor.ok("asset.import", core::json::object({
          {"source", "Runner.png"}, {"options", settings}
        }));
        const auto id = core::uuid::parse(imported.root()["uuid"].as_string());
        REQUIRE(id.has_value());
        const usize steps = context.undo().size();
        SUBCASE("Edit") {
        }
        SUBCASE("Play") {
            (void) editor.ok("play.start");
        }
        select(editor, parent);
        hierarchy_panel panel = {};
        imgui_frame_scope scope(math::vec2(1100.0f, 650.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        editor_ui_test::drop_asset(
          editor, panel, scope, id->to_string(), row_point("Room"), math::vec2(400.0f, 600.0f)
        );
        REQUIRE(context.selection().size() == 1);
        const auto selected = context.selection().primary();
        CHECK(selected.to_string() != parent);
        const auto check_cell = [&]() {
            auto &manager = CONJURE_REQUIRE_NOT_NULL(context.assets());
            REQUIRE(editor_test::pump_until(editor, [&] {
                return manager.state_of(*id) == assets::asset_state::LOADED;
            }));
            editor.pump(2);
            const auto &world = editor.scene().world();
            REQUIRE(world.entity_count() == 2);
            const auto placed = editor.scene().find_guid(selected);
            REQUIRE_FALSE(placed.is_null());
            CHECK(editor.scene().tree().parent_of(placed) == entity_of(editor, parent));
            const auto local = editor.scene().local_transform_of(placed);
            REQUIRE(local.has_value());
            CHECK(local->position == math::vec3(0.0f));
            const auto type = context.components().find(core::string_id(renderer::SPRITE_COMPONENT_TYPE_NAME));
            const auto poseName = core::string_id(renderer::SPRITE_ANIMATION_COMPONENT_TYPE_NAME);
            const auto pose = context.components().find(poseName);
            REQUIRE(type.is_valid());
            REQUIRE(pose.is_valid());
            const auto &sprite = CONJURE_REQUIRE_NOT_NULL(
              static_cast<const renderer::sprite_component *>(world.get_raw(placed, type))
            );
            const auto &animation = CONJURE_REQUIRE_NOT_NULL(
              static_cast<const renderer::sprite_animation_component *>(world.get_raw(placed, pose))
            );
            CHECK(sprite.texture.id() == *id);
            CHECK(sprite.size == math::vec2(0.25f, 0.5f));
            CHECK(animation.frame.is_null());
            const auto &clocks = CONJURE_REQUIRE_NOT_NULL(context.engine_context().spritePlaybacks).entries;
            const auto clock = clocks.find(placed.to_u64());
            REQUIRE(clock != clocks.end());
            CHECK(clock->second.uv(sprite) == math::vec4(0.0f, 0.0f, 0.5f, 1.0f));
        };
        check_cell();
        if (context.play().is_editing()) {
            CHECK(context.undo().size() == steps + 1);
            (void) editor.ok("history.undo");
            CHECK(editor.scene().find_guid(selected).is_null());
            CHECK(editor.scene().world().entity_count() == 1);
            (void) editor.ok("history.redo");
            check_cell();
        } else {
            (void) editor.ok("play.stop");
            CHECK(editor.scene().find_guid(selected).is_null());
            CHECK(editor.scene().world().entity_count() == 1);
            CHECK(context.undo().size() == steps);
        }
    }

    TEST_CASE("hierarchy_panel - a late picture reveals its row through a filter") {
        editor_test::headless_editor editor(editor_test::one_worker_options());
        auto &context = editor.context();
        (void) editor.create_entity("Room");
        editor_test::put_off_pictures(editor, 1);
        const auto id = CONJURE_REQUIRE_NOT_NULL(context.asset_database()).find_by_path("assets://picture_0.png");
        REQUIRE(id.has_value());
        hierarchy_panel panel = {};
        imgui_frame_scope scope(math::vec2(1100.0f, 650.0f));
        editor_test::ui_kit uiKit;
        math::vec2 at = {};
        SUBCASE("over the filtered parent") {
            panel.cache().set_filter("room");
            frames(editor, panel, scope, 2);
            at = row_point("Room");
        }
        SUBCASE("over the empty state") {
            panel.cache().set_filter("missing");
            frames(editor, panel, scope, 2);
            at = CONJURE_REQUIRE_NOT_NULL(record().find(hierarchy_panel::NO_MATCH_KEY)).bounds.centre();
        }
        editor_ui_test::drop_asset(editor, panel, scope, id->to_string(), at, math::vec2(400.0f, 600.0f));
        REQUIRE(context.imports().has_waiting_action());
        CHECK_FALSE(panel.cache().filter().empty());
        REQUIRE(editor_test::pump_until(editor, [&] { return !context.imports().has_waiting_action(); }));
        frames(editor, panel, scope, 2);
        REQUIRE(context.selection().size() == 1);
        CHECK(panel.cache().filter().empty());
        const auto entity = editor.scene().find_guid(context.selection().primary());
        CHECK(panel.cache().find_row(entity).has_value());
        CHECK(editor.scene().name_of(entity).view() == "picture_0");
    }

    TEST_CASE("hierarchy_panel - a pending picture cannot attach to a replacement parent") {
        editor_test::headless_editor editor(editor_test::one_worker_options());
        const auto parent = editor.create_entity("Room");
        auto &context = editor.context();
        editor_test::put_off_pictures(editor, 1);
        const auto id = CONJURE_REQUIRE_NOT_NULL(context.asset_database()).find_by_path("assets://picture_0.png");
        REQUIRE(id.has_value());
        hierarchy_panel panel = {};
        imgui_frame_scope scope(math::vec2(1100.0f, 650.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        editor_ui_test::drop_asset(
          editor, panel, scope, id->to_string(), row_point("Room"), math::vec2(400.0f, 600.0f)
        );
        auto &imports = context.imports();
        REQUIRE(imports.has_waiting_action());
        imports.tick(true);
        (void) editor.ok("entity.destroy", core::json::object({{"entity", parent}}));
        const auto replacement = editor.create_entity("Room");
        REQUIRE(replacement != parent);
        select(editor, replacement);
        const usize steps = context.undo().size();
        REQUIRE(imports.has_waiting_action());
        const testing::log_capture logs;
        imports.tick(false);
        CHECK_FALSE(imports.has_waiting_action());
        CHECK(logs.contains(core::log_level::WARN, "entity.create failed"));
        CHECK(editor.scene().world().entity_count() == 1);
        CHECK(context.selection().primary().to_string() == replacement);
        CHECK(context.undo().size() == steps);
    }

    TEST_CASE("hierarchy_panel - dropping a picture or a first model in a source uses one private step") {
        editor_test::headless_editor editor = {};
        auto &context = editor.context();
        const auto root = editor.create_entity("Park");
        const auto source = editor.ok("prefab.create", core::json::object({{"entity", root}, {"path", "Park"}}));
        core::uuid asset = {};
        bool model = false;
        SUBCASE("first model") {
            asset = core::uuid::parse(editor_ui_test::register_elm(editor)).value();
            model = true;
        }
        SUBCASE("picture") {
            CONJURE_REQUIRE_OK(context.filesystem().write_file("assets://Leaf.png", editor_test::tiny_png_bytes()));
            const auto picture = editor.ok("asset.import", core::json::object({{"source", "Leaf.png"}}));
            asset = core::uuid::parse(picture.root()["uuid"].as_string()).value();
        }
        const auto count = context.undo().size();
        CONJURE_REQUIRE_OK(context.open_prefab(core::uuid::parse(source.root()["uuid"].as_string()).value()));
        auto &view = CONJURE_REQUIRE_NOT_NULL(context.viewed_prefab());
        {
            const prefab_target target(context, view.address());
            REQUIRE(static_cast<bool>(target));
            place_asset(context, asset, {});
        }
        REQUIRE(view.history.size() == 1);
        const auto child = view.selection.primary();
        CHECK(view.scene.tree().parent_of(view.scene.find_guid(child)) == view.root);
        constexpr std::string_view PATH = "assets://elm.prefab.json";
        CHECK(context.filesystem().exists(PATH) == model);
        for (const auto step : {"history.undo", "history.redo"}) {
            const prefab_target target(context, view.address());
            CONJURE_REQUIRE_OK(context.dispatcher().execute({step, core::json::document::object()}));
            const bool undo = std::string_view(step) == "history.undo";
            CHECK(view.scene.find_guid(child).is_null() == undo);
            CHECK(context.filesystem().exists(PATH) == (model && !undo));
        }
        CHECK(context.undo().size() == count);
        CHECK(context.scene().world().entity_count() == 1);
    }

    TEST_CASE("hierarchy_panel - asset placement reuses the model prefab id after both files were deleted outside") {
        editor_test::headless_editor editor = {};
        const auto parent = editor.create_entity("Park");
        const auto model = editor_ui_test::register_elm(editor);
        const auto created = editor.ok("prefab.create", core::json::object({{"asset", model}}));
        const auto prefab = core::uuid::parse(created.root()["uuid"].as_string());
        REQUIRE(prefab.has_value());
        auto &context = editor.context();
        auto &files = context.filesystem();
        auto &database = CONJURE_REQUIRE_NOT_NULL(context.asset_database());
        constexpr std::string_view PATH = "assets://elm.prefab.json";
        constexpr std::string_view META = "assets://elm.prefab.json.meta";
        CONJURE_REQUIRE_OK(files.remove(PATH));
        CONJURE_REQUIRE_OK(files.remove(META));
        CONJURE_REQUIRE_OK(database.scan());
        REQUIRE(database.status_of(*prefab) == assets::asset_record_status::MISSING_SOURCE);
        hierarchy_panel panel = {};
        imgui_frame_scope scope(math::vec2(1100.0f, 650.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        const usize entries = context.undo().size();
        editor_ui_test::drop_asset(editor, panel, scope, model, row_point("Park"), math::vec2(400.0f, 600.0f));
        REQUIRE(context.undo().size() == entries + 1);
        CHECK(database.find_by_path(PATH) == prefab);
        CHECK(database.status_of(*prefab) == assets::asset_record_status::OK);
        CHECK(files.exists(PATH));
        CHECK(files.exists(META));
        const auto guid = context.selection().primary();
        const auto placed = editor.scene().find_guid(guid);
        REQUIRE_FALSE(placed.is_null());
        CHECK(editor.scene().tree().parent_of(placed) == entity_of(editor, parent));
        const auto *instance = editor.scene().world().get<scene::prefab_instance>(placed);
        CHECK(CONJURE_REQUIRE_NOT_NULL(instance).prefab.id() == *prefab);
        (void) editor.ok("history.undo");
        CHECK(editor.scene().find_guid(guid).is_null());
        CHECK_FALSE(files.exists(PATH));
        CHECK_FALSE(files.exists(META));
        CHECK(database.status_of(*prefab) == assets::asset_record_status::MISSING_SOURCE);
        (void) editor.ok("history.redo");
        CHECK(database.find_by_path(PATH) == prefab);
        CHECK(database.status_of(*prefab) == assets::asset_record_status::OK);
        CHECK_FALSE(editor.scene().find_guid(guid).is_null());
    }

    TEST_CASE("hierarchy_panel - asset placement creates a model prefab and its selected instance in one step") {
        editor_test::headless_editor editor = {};
        const auto parent = editor.create_entity("Park");
        const auto model = editor_ui_test::register_elm(editor);
        auto &context = editor.context();
        auto &files = context.filesystem();
        const auto &database = CONJURE_REQUIRE_NOT_NULL(context.asset_database());
        constexpr std::string_view PATH = "assets://elm.prefab.json";
        constexpr std::string_view META = "assets://elm.prefab.json.meta";
        hierarchy_panel panel = {};
        imgui_frame_scope scope(math::vec2(1100.0f, 650.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        const usize entries = context.undo().size();
        editor_ui_test::drop_asset(editor, panel, scope, model, row_point("Park"), math::vec2(400.0f, 600.0f));
        REQUIRE(context.undo().size() == entries + 1);
        REQUIRE(context.selection().size() == 1);
        const auto guid = context.selection().primary();
        const auto prefab = database.find_by_path(PATH);
        REQUIRE(prefab.has_value());
        const auto check_instance = [&]() {
            CHECK(editor.scene().world().entity_count() == 3);
            const auto placed = editor.scene().find_guid(guid);
            REQUIRE_FALSE(placed.is_null());
            CHECK(editor.scene().tree().parent_of(placed) == entity_of(editor, parent));
            const auto local = editor.scene().local_transform_of(placed);
            REQUIRE(local.has_value());
            CHECK(local->position == math::vec3(2.0f, 3.0f, 4.0f));
            const auto children = editor.scene().tree().children_of(placed);
            REQUIRE(children.size() == 1);
            CHECK(editor.scene().name_of(children.front()).view() == "Branch");
            const auto *instance = editor.scene().world().get<scene::prefab_instance>(placed);
            CHECK(CONJURE_REQUIRE_NOT_NULL(instance).prefab.id() == *prefab);
        };
        check_instance();
        const auto generated = files.read_text_file(PATH);
        CONJURE_REQUIRE_OK(generated);
        std::string expected = generated.value();
        SUBCASE("unchanged") {
            (void) editor.ok("history.undo");
            CHECK_FALSE(files.exists(PATH));
            CHECK_FALSE(files.exists(META));
            CHECK_FALSE(database.contains(*prefab));
        }
        SUBCASE("an edit outside the editor protects the file in both directions") {
            auto document = core::json::document::parse(expected);
            CONJURE_REQUIRE_OK(document);
            document.value().set("name", "Edited");
            expected = document.value().to_string();
            CONJURE_REQUIRE_OK(files.write_text_file(PATH, expected));
            (void) editor.ok("history.undo");
            const auto kept = files.read_text_file(PATH);
            CONJURE_REQUIRE_OK(kept);
            CHECK(kept.value() == expected);
            CHECK(files.exists(META));
            CHECK(database.find_by_path(PATH) == prefab);
        }
        CHECK(editor.scene().world().entity_count() == 1);
        CHECK(editor.scene().find_guid(guid).is_null());
        CHECK(files.exists("assets://elm.gltf"));
        (void) editor.ok("history.redo");
        CHECK(database.find_by_path(PATH) == prefab);
        const auto restored = files.read_text_file(PATH);
        CONJURE_REQUIRE_OK(restored);
        CHECK(restored.value() == expected);
        check_instance();
    }

    TEST_CASE("hierarchy_panel - asset placement rolls back a new prefab when the parent is too deep") {
        editor_test::headless_editor editor = {};
        (void) editor.create_entity("Ground");
        (void) editor.ok("scene.save");
        // A legal root subtree of maximum height cannot go one level deeper. The import succeeds and
        // prefab.create writes its files before prefab.instantiate discovers the depth violation.
        std::string source = R"({"asset":{"version":"2.0"},"nodes":[)";
        for (u32 index = 1; index < scene::MAX_HIERARCHY_DEPTH; ++index) {
            source += R"({"children":[)" + std::to_string(index) + "]},";
        }
        source += R"({"name":"Tip"}],"scenes":[{"nodes":[0]}],"scene":0})";
        auto &context = editor.context();
        auto &files = context.filesystem();
        CONJURE_REQUIRE_OK(files.write_text_file("assets://deep.gltf", source));
        const auto model = editor.ok("asset.import", core::json::object({{"source", "deep.gltf"}}));
        REQUIRE(model.root()["status"].as_string() == "OK");
        hierarchy_panel panel = {};
        imgui_frame_scope scope(math::vec2(1100.0f, 650.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        const usize entries = context.undo().size();
        const testing::log_capture logs;
        editor_ui_test::drop_asset(
          editor, panel, scope, model.root()["uuid"].as_string(), row_point("Ground"), math::vec2(400.0f, 600.0f)
        );
        CHECK(logs.contains(core::log_level::WARN, std::format(
          "Could not place 'deep' under 'Ground'. Its hierarchy would exceed {} levels.", scene::MAX_HIERARCHY_DEPTH
        )));
        CHECK_FALSE(logs.contains(core::log_level::WARN, "scene.HIERARCHY_TOO_DEEP"));
        CHECK_FALSE(files.exists("assets://deep.prefab.json"));
        CHECK_FALSE(files.exists("assets://deep.prefab.json.meta"));
        CHECK_FALSE(CONJURE_REQUIRE_NOT_NULL(context.asset_database()).find_by_path("assets://deep.prefab.json"));
        CHECK(files.exists("assets://deep.gltf"));
        CHECK(context.undo().size() == entries);
        CHECK(editor.scene().world().entity_count() == 1);
        CHECK_FALSE(context.scene_dirty());
    }

    TEST_CASE("hierarchy_panel - asset placement too large to undo leaves no prefab, no .meta and no instance") {
        editor_test::headless_editor editor = {};
        (void) editor.create_entity("Park");
        (void) editor.ok("scene.save");
        const auto model = editor_ui_test::register_elm(editor);
        auto &context = editor.context();
        auto &files = context.filesystem();
        hierarchy_panel panel = {};
        imgui_frame_scope scope(math::vec2(1100.0f, 650.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        context.undo().set_size_limit(64);
        const usize entries = context.undo().size();
        const testing::log_capture logs;
        editor_ui_test::drop_asset(editor, panel, scope, model, row_point("Park"), math::vec2(400.0f, 600.0f));
        CHECK(logs.contains(core::log_level::WARN, "could not create 'elm.prefab.json'"));
        CHECK_FALSE(files.exists("assets://elm.prefab.json"));
        CHECK_FALSE(files.exists("assets://elm.prefab.json.meta"));
        CHECK_FALSE(CONJURE_REQUIRE_NOT_NULL(context.asset_database()).find_by_path("assets://elm.prefab.json"));
        CHECK(files.exists("assets://elm.gltf"));
        CHECK(context.undo().size() == entries);
        CHECK(editor.scene().world().entity_count() == 1);
        CHECK_FALSE(context.scene_dirty());
    }

    TEST_CASE("hierarchy_panel - asset placement during Play keeps the prefab and its texture loaded") {
        editor_test::headless_editor editor = {};
        (void) editor.create_entity("Room");
        const auto original = editor.create_entity("Lamp");
        auto &context = editor.context();
        auto &manager = CONJURE_REQUIRE_NOT_NULL(context.assets());
        CONJURE_REQUIRE_OK(context.filesystem().write_file("assets://lamp.png", editor_test::tiny_png_bytes()));
        const auto imported = editor.ok("asset.import", core::json::object({{"source", "lamp.png"}}));
        const auto texture = core::uuid::parse(imported.root()["uuid"].as_string());
        REQUIRE(texture.has_value());
        (void) editor.ok("component.add", core::json::object({
          {"entity", original}, {"type", "sprite"}, {"value", core::json::object({{"texture", texture->to_string()}})},
        }));
        REQUIRE(editor_test::pump_until(editor, [&] {
            return manager.state_of(*texture) == assets::asset_state::LOADED;
        }));
        const auto created = editor.ok("prefab.create", core::json::object({{"entity", original}, {"path", "lamp"}}));
        const auto prefab = core::uuid::parse(created.root()["uuid"].as_string());
        REQUIRE(prefab.has_value());
        // Neither asset can be kept alive by the original instance or by the scene saved for Stop.
        (void) editor.ok("entity.destroy", core::json::object({{"entity", original}}));
        (void) editor.ok("asset.unload_unused");
        (void) editor.ok("play.start");
        REQUIRE(manager.state_of(*prefab) == assets::asset_state::UNLOADED);
        REQUIRE(manager.state_of(*texture) == assets::asset_state::UNLOADED);

        hierarchy_panel panel = {};
        imgui_frame_scope scope(math::vec2(1100.0f, 650.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        editor_ui_test::drop_asset(
          editor, panel, scope, prefab->to_string(), row_point("Room"), math::vec2(400.0f, 600.0f)
        );
        REQUIRE(editor.scene().world().entity_count() == 2);
        REQUIRE(editor_test::pump_until(editor, [&] {
            return manager.state_of(*prefab) == assets::asset_state::LOADED &&
              manager.state_of(*texture) == assets::asset_state::LOADED;
        }));
        (void) manager.collect();
        CHECK(manager.state_of(*prefab) == assets::asset_state::LOADED);
        CHECK(manager.state_of(*texture) == assets::asset_state::LOADED);
        (void) editor.ok("play.stop");
    }

    TEST_CASE("hierarchy_panel - asset placement during Play accepts a prefab and refuses to create one") {
        editor_test::headless_editor editor = {};
        const auto parent = editor.create_entity("Room");
        const auto original = editor.create_entity("Lamp");
        const auto prefab = editor.ok("prefab.create", core::json::object({{"entity", original}, {"path", "lamp"}}));
        const auto model = editor_ui_test::register_elm(editor);
        const usize entries = editor.context().undo().size();
        (void) editor.ok("play.start");
        hierarchy_panel panel = {};
        imgui_frame_scope scope(math::vec2(1100.0f, 650.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        const math::vec2 size(400.0f, 600.0f);
        editor_ui_test::drop_asset(editor, panel, scope, model, row_point("Room"), size);
        CHECK_FALSE(editor.context().filesystem().exists("assets://elm.prefab.json"));
        CHECK_FALSE(editor.context().filesystem().exists("assets://elm.prefab.json.meta"));
        CHECK(editor.scene().world().entity_count() == 2);
        const auto id = prefab.root()["uuid"].as_string();
        editor_ui_test::drop_asset(editor, panel, scope, id, row_point("Room"), size);
        REQUIRE(editor.scene().world().entity_count() == 3);
        REQUIRE(editor.context().selection().size() == 1);
        const auto guid = editor.context().selection().primary();
        const auto placed = editor.scene().find_guid(guid);
        REQUIRE_FALSE(placed.is_null());
        CHECK(editor.scene().tree().parent_of(placed) == entity_of(editor, parent));
        (void) editor.ok("play.stop");
        CHECK(editor.scene().find_guid(guid).is_null());
        CHECK(editor.scene().world().entity_count() == 2);
        CHECK(editor.context().undo().size() == entries);
    }
#endif

    TEST_CASE("regression - dropping an entity below the last row reparents it to the root") {
        editor_test::headless_editor editor = {};
        const std::string root = editor.create_entity("Root");
        const std::string child = editor.create_entity("Child", root);
        hierarchy_panel panel = {};
        panel.cache().set_expanded(editor.scene(), entity_of(editor, root), true);
        imgui_frame_scope scope(math::vec2(1280.0f, 2000.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        REQUIRE(panel.cache().rows().size() == 2);
        const math::vec2 source = row_point("Child");
        const ImGuiWindow *tree = tree_window();
        const math::vec2 below(source.x, tree->Pos.y + tree->Size.y - 20.0f);
        REQUIRE(below.y > source.y + 100.0f);
        drag(editor, panel, scope, source, below);
        CHECK(editor.scene().tree().parent_of(entity_of(editor, child)).is_null());
    }

    TEST_CASE("regression - the hierarchy clipper draws only the rows that fit the window") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("entity.create_many", core::json::object({{"count", 200}}));
        hierarchy_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 2000.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        // The tree's height in 22 px rows, and the rows the view keeps whatever it shows (its keyboard's row).
        const u32 fitting = static_cast<u32>(tree_window()->Size.y / 22.0f) + 3;
        CHECK(panel.rows_drawn() > 0);
        CHECK(panel.rows_drawn() <= fitting);
    }

    TEST_CASE("hierarchy_panel - clicking away from an inline rename commits the typed name and releases the focus") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Target");
        hierarchy_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 2000.0f));
        editor_test::ui_kit uiKit;
        draw(editor, panel, scope);
        panel.begin_rename(editor.context(), entity_of(editor, guid));
        frames(editor, panel, scope, 2);
        // The field starts with the name selected: typing replaces it.
        ImGui::GetIO().AddInputCharactersUTF8("Renamed");
        frames(editor, panel, scope, 2);
        // Outside the window: the field loses the focus, which commits what was typed.
        click(editor, panel, scope, math::vec2(900.0f, 900.0f));
        CHECK(editor.scene().name_of(entity_of(editor, guid)).view() == "Renamed");
        CHECK_FALSE(panel.is_renaming());
        draw(editor, panel, scope);
        CHECK(ImGui::GetActiveID() == 0);
        CHECK(panel.cache().rows()[0].nameId.view() == "Renamed");
    }

    TEST_CASE("hierarchy_panel - Escape cancels an inline rename and keeps the name") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Kept");
        hierarchy_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 2000.0f));
        editor_test::ui_kit uiKit;
        draw(editor, panel, scope);
        panel.begin_rename(editor.context(), entity_of(editor, guid));
        frames(editor, panel, scope, 2);
        ImGui::GetIO().AddInputCharactersUTF8("Discarded");
        draw(editor, panel, scope);
        const usize undo = editor.context().undo().size();
        press(editor, panel, scope, ImGuiKey_Escape);
        draw(editor, panel, scope);
        CHECK_FALSE(panel.is_renaming());
        CHECK(editor.scene().name_of(entity_of(editor, guid)).view() == "Kept");
        CHECK(editor.context().undo().size() == undo);
    }

    TEST_CASE("hierarchy_panel - Enter commits a rename as one entity.rename, the same name none") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Kept");
        hierarchy_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 2000.0f));
        editor_test::ui_kit uiKit;
        draw(editor, panel, scope);
        const usize undo = editor.context().undo().size();
        // Enter on the unchanged name: no command, no undo step.
        panel.begin_rename(editor.context(), entity_of(editor, guid));
        frames(editor, panel, scope, 2);
        press(editor, panel, scope, ImGuiKey_Enter);
        draw(editor, panel, scope);
        CHECK_FALSE(panel.is_renaming());
        CHECK(editor.context().undo().size() == undo);
        // A new name: one undo step.
        panel.begin_rename(editor.context(), entity_of(editor, guid));
        frames(editor, panel, scope, 2);
        ImGui::GetIO().AddInputCharactersUTF8("Fresh");
        draw(editor, panel, scope);
        press(editor, panel, scope, ImGuiKey_Enter);
        draw(editor, panel, scope);
        CHECK(editor.scene().name_of(entity_of(editor, guid)).view() == "Fresh");
        CHECK(editor.context().undo().size() == undo + 1);
        // A rename whose entity goes meanwhile ends without a command.
        panel.begin_rename(editor.context(), entity_of(editor, guid));
        frames(editor, panel, scope, 2);
        (void) editor.ok("entity.destroy", core::json::object({{"entity", guid}}));
        frames(editor, panel, scope, 2);
        CHECK_FALSE(panel.is_renaming());
        // begin_rename of an entity the scene does not hold does nothing.
        panel.begin_rename(editor.context(), ecs::NULL_ENTITY);
        CHECK_FALSE(panel.is_renaming());
    }

    TEST_CASE("hierarchy_panel - F2 renames the primary selection") {
        editor_test::headless_editor editor = {};
        (void) editor.create_entity("First");
        const std::string second = editor.create_entity("Second");
        hierarchy_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 2000.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        // Clicking the row selects it and gives the tree the keyboard; F2 then works with the mouse away from it.
        click(editor, panel, scope, row_point("Second"));
        REQUIRE(editor.context().selection().primary().to_string() == second);
        scope.set_mouse(row_point("Second") + math::vec2(0.0f, 200.0f), false);
        draw(editor, panel, scope);
        press(editor, panel, scope, ImGuiKey_F2);
        CHECK(panel.is_renaming());
        draw(editor, panel, scope);
        const kit::record_item *field = record().find("##rename");
        REQUIRE(field != nullptr);
        CHECK(ImGui::GetActiveID() == field_of("rename"));
    }

    TEST_CASE("hierarchy_panel - #418 Del while a name is typed takes the text, never the entity") {
        editor_test::headless_editor editor = {};
        (void) editor.create_entity("First");
        const std::string second = editor.create_entity("Second");
        hierarchy_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 2000.0f));
        ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;       // as the editor has it
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        click(editor, panel, scope, row_point("Second"));
        press(editor, panel, scope, ImGuiKey_F2);
        frames(editor, panel, scope, 2);
        REQUIRE(ImGui::GetActiveID() == field_of("rename"));
        REQUIRE(uiKit.kit().edits().buffer() == "Second");
        // The whole name is selected as the edit starts.
        press(editor, panel, scope, ImGuiKey_Delete);
        CHECK(uiKit.kit().edits().buffer().empty());
        CHECK(panel.is_renaming());
        CHECK_FALSE(entity_of(editor, second).is_null());
        press(editor, panel, scope, ImGuiKey_Escape);
        frames(editor, panel, scope, 2);
        CHECK_FALSE(panel.is_renaming());
        CHECK(editor.scene().name_of(entity_of(editor, second)).view() == "Second");
        // The edit over, the same key is the tree's again.
        press(editor, panel, scope, ImGuiKey_Delete);
        frames(editor, panel, scope, 2);
        CHECK(entity_of(editor, second).is_null());
    }

    TEST_CASE("hierarchy_panel - shift-click selects the range from the anchor row") {
        editor_test::headless_editor editor = {};
        std::array<std::string, 5> guids = {};
        for (usize index = 0; index < guids.size(); ++index) {
            guids[index] = editor.create_entity(std::string("Row") + std::to_string(index));
        }
        hierarchy_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 2000.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        click(editor, panel, scope, row_point("Row1"));
        REQUIRE(editor.context().selection().size() == 1);
        ImGuiIO &io = ImGui::GetIO();
        io.AddKeyEvent(ImGuiMod_Shift, true);
        click(editor, panel, scope, row_point("Row3"));
        io.AddKeyEvent(ImGuiMod_Shift, false);
        draw(editor, panel, scope);
        const selection_set &selection = editor.context().selection();
        CHECK(selection.size() == 3);
        for (usize index = 0; index < guids.size(); ++index) {
            CAPTURE(index);
            CHECK(selection.contains(*core::uuid::parse(guids[index])) == (index >= 1 && index <= 3));
        }
        // The clicked row becomes the primary; the anchor stays, so a second range starts from row 1 again.
        CHECK(selection.primary().to_string() == guids[3]);
        io.AddKeyEvent(ImGuiMod_Shift, true);
        click(editor, panel, scope, row_point("Row0"));
        io.AddKeyEvent(ImGuiMod_Shift, false);
        draw(editor, panel, scope);
        CHECK(selection.size() == 2);
        CHECK(selection.contains(*core::uuid::parse(guids[0])));
        CHECK(selection.contains(*core::uuid::parse(guids[1])));
        // Ctrl+Shift adds the range to what is selected.
        click(editor, panel, scope, row_point("Row4"));
        io.AddKeyEvent(ctrl_modifier(), true);
        io.AddKeyEvent(ImGuiMod_Shift, true);
        click(editor, panel, scope, row_point("Row0"));
        io.AddKeyEvent(ImGuiMod_Shift, false);
        io.AddKeyEvent(ctrl_modifier(), false);
        draw(editor, panel, scope);
        CHECK(selection.size() == 5);
    }

    TEST_CASE("hierarchy_panel - only the scene row opens scene settings and a new scene leaves them") {
        editor_test::headless_editor editor = {};
        (void) editor.create_entity("Picked");
        hierarchy_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 2000.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        const auto &selection = editor.context().selection();
        click(editor, panel, scope, row_point("test"));
        REQUIRE(selection.scene_selected());
        CHECK(selection.empty());
        const auto *tree = tree_window();
        click(editor, panel, scope, math::vec2(150.0f, tree->Pos.y + tree->Size.y - 20.0f));
        CHECK_FALSE(selection.scene_selected());
        click(editor, panel, scope, row_point("test"));
        click(editor, panel, scope, row_point("Picked"));
        CHECK_FALSE(selection.scene_selected());
        CHECK(selection.size() == 1);
        click(editor, panel, scope, row_point("test"));
        REQUIRE(selection.scene_selected());
        (void) editor.ok("scene.new", core::json::object({{"name", "Another"}, {"discard", true}}));
        CHECK_FALSE(selection.scene_selected());
    }

    TEST_CASE("hierarchy_panel - a click below the rows or on the scene's row clears the selection") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Picked");
        hierarchy_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 2000.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        click(editor, panel, scope, row_point("Picked"));
        REQUIRE(editor.context().selection().size() == 1);
        const ImGuiWindow *tree = tree_window();
        click(editor, panel, scope, math::vec2(150.0f, tree->Pos.y + tree->Size.y - 20.0f));
        CHECK(editor.context().selection().empty());
        click(editor, panel, scope, row_point("Picked"));
        REQUIRE(editor.context().selection().size() == 1);
        const std::string_view sceneName = "test";
        click(editor, panel, scope, row_point(sceneName));
        CHECK(editor.context().selection().empty());
        (void) guid;
    }

    TEST_CASE("regression - a selection made outside the tree expands the selected entity's ancestors") {
        editor_test::headless_editor editor = {};
        const std::string root = editor.create_entity("Root");
        const std::string mid = editor.create_entity("Mid", root);
        const std::string leaf = editor.create_entity("Leaf", mid);
        hierarchy_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 2000.0f));
        editor_test::ui_kit uiKit;
        draw(editor, panel, scope);
        REQUIRE(panel.cache().rows().size() == 1);
        select(editor, leaf);
        panel.update(editor.context());
        CHECK(panel.cache().is_expanded(editor.scene(), entity_of(editor, root)));
        CHECK(panel.cache().is_expanded(editor.scene(), entity_of(editor, mid)));
        CHECK(panel.cache().rows().size() == 3);
        draw(editor, panel, scope);
        // The scene's row and the three entities.
        CHECK(panel.rows_drawn() == 4);
    }

    TEST_CASE("hierarchy_panel - a selection made outside the tree scrolls its row into view") {
        editor_test::headless_editor editor = {};
        const core::json::document created = editor.ok("entity.create_many", core::json::object({{"count", 300}}));
        const std::string last = std::string(created.root()["guids"][299].as_string());
        hierarchy_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 2000.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        CHECK(tree_window()->Scroll.y == 0.0f);
        select(editor, last);
        frames(editor, panel, scope, 3);
        CHECK(tree_window()->Scroll.y > 0.0f);
        bool shown = false;
        const ecs::entity target = entity_of(editor, last);
        const std::optional<usize> row = panel.cache().find_row(target);
        REQUIRE(row.has_value());
        const f32 top = static_cast<f32>(*row + 1) * 22.0f;
        shown = top >= tree_window()->Scroll.y && top + 22.0f <= tree_window()->Scroll.y + tree_window()->Size.y;
        CHECK(shown);
    }

    TEST_CASE("hierarchy_panel - a Ctrl-click in the tree does not suppress the next outside reveal") {
        editor_test::headless_editor editor = {};
        (void) editor.create_entity("First");
        const std::string second = editor.create_entity("Second");
        const std::string mid = editor.create_entity("Mid", second);
        const std::string leaf = editor.create_entity("Leaf", mid);
        hierarchy_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 2000.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        ImGuiIO &io = ImGui::GetIO();
        click(editor, panel, scope, row_point("First"));
        io.AddKeyEvent(ctrl_modifier(), true);
        click(editor, panel, scope, row_point("Second"));
        // Ctrl-clicking the selected First again removes it and leaves the primary (Second) where it was.
        click(editor, panel, scope, row_point("First"));
        io.AddKeyEvent(ctrl_modifier(), false);
        draw(editor, panel, scope);
        REQUIRE(editor.context().selection().size() == 1);
        REQUIRE(editor.context().selection().primary().to_string() == second);
        CHECK_FALSE(panel.cache().is_expanded(editor.scene(), entity_of(editor, mid)));
        select(editor, leaf);
        panel.update(editor.context());
        CHECK(panel.cache().is_expanded(editor.scene(), entity_of(editor, second)));
        CHECK(panel.cache().is_expanded(editor.scene(), entity_of(editor, mid)));
    }

    TEST_CASE("hierarchy_panel - rows draw disabled dimmed, prefabs with the prefab icon and play markers") {
        editor_test::headless_editor editor = {};
        const std::string pinned = editor.create_entity("Pinned");
        const std::string touched = editor.create_entity("Touched");
        const std::string asleep = editor.create_entity("Asleep");
        const std::string tree = editor.create_entity("Tree");
        hierarchy_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 2000.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        CHECK(row_of("Asleep").text == kit::colour_token::BODY_TEXT);
        CHECK(vertices_in(token(kit::colour_token::PREFAB), row_of("Tree").bounds) == 0);
        CHECK(vertices_in(token(kit::colour_token::PERSIST), row_of("Pinned").bounds) == 0);

        (void) editor.ok("entity.set_enabled", core::json::object({{"entity", asleep}, {"enabled", false}}));
        (void) editor.ok("prefab.create", core::json::object({{"entity", tree}, {"path", "prefabs/tree"}}));
        draw(editor, panel, scope);
        CHECK(row_of("Asleep").text == kit::colour_token::DIMMED_TEXT);
        // A prefab instance shows the prefab icon, in the prefab colour of its own paint.
        CHECK(vertices_in(token(kit::colour_token::PREFAB), row_of("Tree").bounds) > 0);

        (void) editor.ok("play.start");
        (void) editor.ok("play.persist", core::json::object({{"entity", pinned}}));
        draw(editor, panel, scope);
        // editor UX round 2, item 15: pinned whole shows the pin alone, in the persist tone in the pin's column; no
        // "entity" text follows the name.
        CHECK(record().text_of(row_of("Pinned")) == "Pinned");
        CHECK(vertices_in(token(kit::colour_token::PERSIST), row_of("Pinned").bounds) > 0);
        const kit::rect pinnedRow = row_of("Pinned").bounds;
        CHECK(drawn_inside(token(kit::colour_token::PERSIST), pinnedRow, marker_columns(pinnedRow).pin));
        CHECK(vertices_in(token(kit::colour_token::PLAY), row_of("Touched").bounds) == 0);
        (void) editor.ok(
          "entity.set_transform",
          core::json::object({{"entity", touched}, {"position", core::json::array({1.0f, 0.0f, 0.0f})}})
        );
        draw(editor, panel, scope);
        // Changed by an edit no pin keeps: the change dot in play, in its column.
        CHECK(vertices_in(token(kit::colour_token::PLAY), row_of("Touched").bounds) > 0);
        const kit::rect touchedRow = row_of("Touched").bounds;
        CHECK(drawn_inside(token(kit::colour_token::PLAY), touchedRow, marker_columns(touchedRow).dot));
        (void) editor.ok("play.stop");
        draw(editor, panel, scope);
        CHECK(record().text_of(row_of("Pinned")) == "Pinned");
        CHECK(vertices_in(token(kit::colour_token::PERSIST), row_of("Pinned").bounds) == 0);
        CHECK(vertices_in(token(kit::colour_token::PLAY), row_of("Touched").bounds) == 0);
    }

    TEST_CASE("hierarchy_panel - a selected row draws its name in accentText on accentSoft, whatever the row is") {
        std::string_view name = "";
        SUBCASE("High contrast") {
            name = "High contrast";
        }
        SUBCASE("Midnight") {
            name = "Midnight";
        }
        CAPTURE(name);
        editor_test::headless_editor editor = {};
        testing::temp_directory directory = {};
        const std::string picked = editor.create_entity("Picked");
        (void) editor.create_entity("Other");
        (void) editor.ok("entity.set_enabled", core::json::object({{"entity", picked}, {"enabled", false}}));
        select(editor, picked);
        hierarchy_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 2000.0f));
        editor_test::ui_kit uiKit;
        uiKit.load_fonts(directory.path() / "fonts");
        editor.context().themes().request(name);
        REQUIRE(editor.context().themes().active().name == name);
        frames(editor, panel, scope, 2);
        // Four vertices a glyph: "Picked" in accentText on accentSoft, though it is disabled; "Other" in the text.
        const usize pickedVertices = 4 * std::string_view("Picked").size();
        const usize otherVertices = 4 * std::string_view("Other").size();
        const kit::rect pickedRow = row_of("Picked").bounds;
        const kit::rect otherRow = row_of("Other").bounds;
        CHECK(vertices_in(token(kit::colour_token::ACCENT_TEXT), pickedRow, true) == pickedVertices);
        CHECK(vertices_in(token(kit::colour_token::ACCENT_SOFT), pickedRow) > 0);
        CHECK(vertices_in(token(kit::colour_token::DIMMED_TEXT), pickedRow, true) == 0);
        CHECK(vertices_in(token(kit::colour_token::BODY_TEXT), otherRow, true) == otherVertices);

        // Not selected, the disabled row is dimmed again and nothing lies on accentSoft.
        (void) editor.ok("selection.clear");
        draw(editor, panel, scope);
        CHECK(vertices_in(token(kit::colour_token::ACCENT_TEXT), pickedRow, true) == 0);
        CHECK(vertices_in(token(kit::colour_token::ACCENT_SOFT), pickedRow) == 0);
        CHECK(vertices_in(token(kit::colour_token::DIMMED_TEXT), pickedRow, true) == pickedVertices);
    }

    TEST_CASE("hierarchy_panel - the scene's row heads the tree, collapses it and takes drops inside only") {
        editor_test::headless_editor editor = {};
        const std::string root = editor.create_entity("Root");
        const std::string child = editor.create_entity("Child", root);
        hierarchy_panel panel = {};
        panel.cache().set_expanded(editor.scene(), entity_of(editor, root), true);
        imgui_frame_scope scope(math::vec2(1280.0f, 2000.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        const std::string sceneName("test");
        const kit::record_item &heading = row_of(sceneName);
        CHECK(heading.role == kit::type_role::HEADING);
        CHECK(heading.text == kit::colour_token::STRONG);
        // Above every entity's row.
        CHECK(heading.bounds.max.y <= row_of("Root").bounds.min.y);

        // Its chevron collapses the whole scene to the one row, and opens it again.
        const kit::rect &bounds = heading.bounds;
        click(editor, panel, scope, math::vec2(bounds.min.x + 4.0f + 6.0f + 5.0f, bounds.centre().y));
        CHECK_FALSE(panel.scene_expanded());
        CHECK(panel.rows_drawn() == 1);
        click(editor, panel, scope, math::vec2(bounds.min.x + 4.0f + 6.0f + 5.0f, bounds.centre().y));
        CHECK(panel.scene_expanded());

        // Child dropped on the scene's row, anywhere on it, becomes the last root; the row itself is never dragged.
        drag(editor, panel, scope, row_point("Child"), row_top(sceneName));
        CHECK(editor.scene().tree().parent_of(entity_of(editor, child)).is_null());
        CHECK(root_names(editor).back() == "Child");
        const usize undo = editor.context().undo().size();
        drag(editor, panel, scope, row_point(sceneName), row_point("Root"));
        CHECK(editor.context().undo().size() == undo);
    }

    TEST_CASE("hierarchy_panel - a drop before or after a row makes a sibling there, inside a child, never in itself") {
        editor_test::headless_editor editor = {};
        const std::string first = editor.create_entity("Alpha");
        (void) editor.create_entity("Bravo");
        const std::string third = editor.create_entity("Charlie");
        hierarchy_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 2000.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        REQUIRE(root_names(editor) == std::vector<std::string>{"Alpha", "Bravo", "Charlie"});

        // Charlie onto Alpha's top quarter: before it, the first root.
        drag(editor, panel, scope, row_point("Charlie"), row_top("Alpha"));
        CHECK(root_names(editor) == std::vector<std::string>{"Charlie", "Alpha", "Bravo"});
        // Charlie, now first, onto Bravo's bottom quarter: after it (its own place left counts).
        drag(editor, panel, scope, row_point("Charlie"), row_bottom("Bravo"));
        CHECK(root_names(editor) == std::vector<std::string>{"Alpha", "Bravo", "Charlie"});
        // Dropped where it already is (Bravo before Charlie, whose top it is dropped on): no edit, no undo step.
        const usize undo = editor.context().undo().size();
        drag(editor, panel, scope, row_point("Bravo"), row_top("Charlie"));
        CHECK(editor.context().undo().size() == undo);
        CHECK(root_names(editor) == std::vector<std::string>{"Alpha", "Bravo", "Charlie"});

        // Alpha into Bravo's middle: its last child, and Bravo opens to show it.
        drag(editor, panel, scope, row_point("Alpha"), row_point("Bravo"));
        const ecs::entity bravo = editor.scene().tree().parent_of(entity_of(editor, first));
        REQUIRE_FALSE(bravo.is_null());
        CHECK(editor.scene().name_of(bravo).view() == "Bravo");
        CHECK(panel.cache().is_expanded(editor.scene(), bravo));
        draw(editor, panel, scope);
        // Bravo dropped into its own child Alpha: refused by the tree, so nothing is sent and nothing warns.
        const usize warnings = editor.log().count(core::log_level::WARN);
        const usize before = editor.context().undo().size();
        drag(editor, panel, scope, row_point("Bravo"), row_point("Alpha"));
        CHECK(editor.context().undo().size() == before);
        CHECK(editor.log().count(core::log_level::WARN) == warnings);
        CHECK(editor.scene().tree().parent_of(bravo).is_null());
        // Alpha, a child, after Charlie (a root): a root after it.
        drag(editor, panel, scope, row_point("Alpha"), row_bottom("Charlie"));
        CHECK(root_names(editor) == std::vector<std::string>{"Bravo", "Charlie", "Alpha"});
        (void) third;
    }

    TEST_CASE("hierarchy_panel - a drop that leaves the entity last where it is sends nothing: scene row, end, own") {
        editor_test::headless_editor editor = {};
        (void) editor.create_entity("Alpha");
        const std::string root = editor.create_entity("Root");
        const std::string first = editor.create_entity("First", root);
        const std::string last = editor.create_entity("Last", root);
        (void) editor.create_entity("Charlie");
        hierarchy_panel panel = {};
        panel.cache().set_expanded(editor.scene(), entity_of(editor, root), true);
        imgui_frame_scope scope(math::vec2(1280.0f, 2000.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        const std::string sceneName("test");
        const std::vector<std::string> roots = {"Alpha", "Root", "Charlie"};
        REQUIRE(root_names(editor) == roots);
        const usize undo = editor.context().undo().size();
        const u64 revision = editor.context().revision();
        // The last root onto the scene's row, and below the rows: already the last root.
        drag(editor, panel, scope, row_point("Charlie"), row_point(sceneName));
        CHECK(editor.context().undo().size() == undo);
        const ImGuiWindow *tree = tree_window();
        const math::vec2 below(150.0f, tree->Pos.y + tree->Size.y - 20.0f);
        drag(editor, panel, scope, row_point("Charlie"), below);
        CHECK(editor.context().undo().size() == undo);
        // The last child into its own parent: already its last child.
        drag(editor, panel, scope, row_point("Last"), row_point("Root"));
        CHECK(editor.context().undo().size() == undo);
        CHECK(editor.context().revision() == revision);
        CHECK(root_names(editor) == roots);
        // Not the last: First into its own parent goes after Last, one undo step; a root below the rows goes last.
        drag(editor, panel, scope, row_point("First"), row_point("Root"));
        CHECK(editor.context().undo().size() == undo + 1);
        const std::span<const ecs::entity> children = editor.scene().tree().children_of(entity_of(editor, root));
        REQUIRE(children.size() == 2);
        CHECK(children[0] == entity_of(editor, last));
        CHECK(children[1] == entity_of(editor, first));
        drag(editor, panel, scope, row_point("Alpha"), below);
        CHECK(editor.context().undo().size() == undo + 2);
        CHECK(root_names(editor) == std::vector<std::string>{"Root", "Charlie", "Alpha"});
    }

    TEST_CASE("hierarchy_panel - an entity dropped anywhere under itself, at any depth, is refused without a WARN") {
        editor_test::headless_editor editor = {};
        const std::string root = editor.create_entity("Root");
        const std::string mid = editor.create_entity("Mid", root);
        const std::string leaf = editor.create_entity("Leaf", mid);
        hierarchy_panel panel = {};
        panel.cache().set_expanded(editor.scene(), entity_of(editor, root), true);
        panel.cache().set_expanded(editor.scene(), entity_of(editor, mid), true);
        imgui_frame_scope scope(math::vec2(1280.0f, 2000.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        REQUIRE(row_named("Leaf") != nullptr);
        const usize warnings = editor.log().count(core::log_level::WARN);
        const usize undo = editor.context().undo().size();
        // Root before, after and inside its grandchild Leaf: no marker, nothing sent.
        drag(editor, panel, scope, row_point("Root"), row_top("Leaf"));
        drag(editor, panel, scope, row_point("Root"), row_bottom("Leaf"));
        drag(editor, panel, scope, row_point("Root"), row_point("Leaf"));
        CHECK(editor.context().undo().size() == undo);
        CHECK(editor.log().count(core::log_level::WARN) == warnings);
        CHECK(editor.scene().tree().parent_of(entity_of(editor, root)).is_null());
        CHECK(editor.scene().tree().parent_of(entity_of(editor, mid)) == entity_of(editor, root));
        CHECK(editor.scene().tree().parent_of(entity_of(editor, leaf)) == entity_of(editor, mid));
    }

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    TEST_CASE("hierarchy_panel - among selected cameras the clicked row alone moves") {
        editor_test::headless_editor editor = {};
        const auto lens = editor.create_entity("Lens");
        const auto game = editor.create_entity("Main");
        (void) editor.ok("component.add", core::json::object({{"entity", lens}, {"type", "camera"}}));
        (void) editor.ok("component.add", core::json::object({
          {"entity", game}, {"type", "camera"}, {"value", core::json::object({{"isMain", true}, {"priority", 9}})},
        }));
        (void) editor.ok("selection.set", core::json::object({{"entities", core::json::array({lens, game})}}));
        const auto eye = math::vec3(7.0f, 1.0f, 3.0f);
        editor.context().camera().set_look_at(eye, math::vec3(0.0f));
        hierarchy_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 2000.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        right_click(editor, panel, scope, row_point("Lens"));
        REQUIRE(editor.context().selection().size() == 2);
        choose(editor, panel, scope, "camera_to_view");
        CHECK(editor.scene().local_transform_of(entity_of(editor, lens))->position == eye);
        CHECK(editor.scene().local_transform_of(entity_of(editor, game))->position == math::vec3(0.0f));
        CHECK(editor.context().selection().size() == 2);
    }

    TEST_CASE("hierarchy_panel - a camera row sets the view in one reversible edit") {
        editor_test::headless_editor editor = {};
        const auto camera = editor.create_entity("Lens");
        (void) editor.ok("component.add", core::json::object({{"entity", camera}, {"type", "camera"}}));
        const auto eye = math::vec3(7.0f, 1.0f, 3.0f);
        editor.context().camera().set_look_at(eye, math::vec3(0.0f));
        hierarchy_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 2000.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        const auto history = editor.context().undo().size();
        right_click(editor, panel, scope, row_point("Lens"));
        choose(editor, panel, scope, "camera_to_view");
        const auto position = [&] { return editor.scene().local_transform_of(entity_of(editor, camera))->position; };
        CHECK(position() == eye);
        CHECK(editor.context().undo().size() == history + 1);
        (void) editor.ok("history.undo");
        CHECK(position() == math::vec3(0.0f));
        (void) editor.ok("history.redo");
        CHECK(position() == eye);
    }
#endif

    TEST_CASE("hierarchy_panel - Focus, a double click and Enter on a row frame its entity, never on the scene's row") {
        editor_test::headless_editor editor = {};
        const std::string nearby = editor.create_entity("Near");
        const std::string distant = editor.create_entity("Far");
        (void) editor.ok(
          "entity.set_transform",
          core::json::object({{"entity", nearby}, {"position", core::json::array({4.0f, 0.0f, 0.0f})}})
        );
        (void) editor.ok(
          "entity.set_transform",
          core::json::object({{"entity", distant}, {"position", core::json::array({-30.0f, 12.0f, 0.0f})}})
        );
        hierarchy_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 2000.0f));
        editor_test::ui_kit uiKit;
        ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        frames(editor, panel, scope, 2);
        const auto target = [&]() {
            return editor.context().camera().target();
        };
        const auto look_at_origin = [&]() {
            (void) editor.ok(
              "view.set_camera",
              core::json::object({
                {"position", core::json::array({0.0f, 0.0f, 10.0f})},
                {"target", core::json::array({0.0f, 0.0f, 0.0f})},
              })
            );
            REQUIRE(glm::length(target()) < 1.0e-4f);
        };
        const auto double_click = [&](const math::vec2 &point) {
            scope.set_mouse(point, false);
            draw(editor, panel, scope);
            for (int clickIndex = 0; clickIndex < 2; ++clickIndex) {
                scope.set_mouse(point, true);
                draw(editor, panel, scope);
                scope.set_mouse(point, false);
                draw(editor, panel, scope);
            }
            frames(editor, panel, scope, 20);
        };
        // The context menu's Focus frames the row's entity.
        look_at_origin();
        right_click(editor, panel, scope, row_point("Far"));
        choose(editor, panel, scope, "focus");
        CHECK(target().x == doctest::Approx(-30.0f).epsilon(0.01));
        CHECK(target().y == doctest::Approx(12.0f).epsilon(0.01));
        // A double click frames its row's entity, the row it was on (the scene's row is row 0, so never the next).
        look_at_origin();
        double_click(row_point("Near"));
        CHECK(target().x == doctest::Approx(4.0f).epsilon(0.01));
        CHECK(std::abs(target().y) < 0.01f);
        // Enter on the keyboard's row frames it.
        look_at_origin();
        click(editor, panel, scope, row_point("Far"));
        scope.set_mouse(math::vec2(900.0f, 1900.0f), false);
        draw(editor, panel, scope);
        press(editor, panel, scope, ImGuiKey_Enter);
        frames(editor, panel, scope, 2);
        CHECK(target().x == doctest::Approx(-30.0f).epsilon(0.01));
        // On the scene's row neither a double click nor Enter sends anything.
        look_at_origin();
        const usize warnings = editor.log().count(core::log_level::WARN);
        const std::string_view sceneName = "test";
        double_click(row_point(sceneName));
        scope.set_mouse(math::vec2(900.0f, 1900.0f), false);
        draw(editor, panel, scope);
        press(editor, panel, scope, ImGuiKey_Enter);
        frames(editor, panel, scope, 2);
        CHECK(glm::length(target()) < 1.0e-4f);
        CHECK(editor.log().count(core::log_level::WARN) == warnings);
    }

    TEST_CASE("regression - #436 new rows show through a filter and start the next Shift range") {
        editor_test::headless_editor editor = {};
        const auto lamp = editor.create_entity("Lamp");
        (void) editor.create_entity("Middle");
        const auto tail = editor.create_entity("Tail");
        hierarchy_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 2000.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        click(editor, panel, scope, row_point("Lamp"));
        const auto &selection = editor.context().selection();
        REQUIRE(selection.primary().to_string() == lamp);
        const std::string sceneName("test");
        auto &cache = panel.cache();
        cache.set_filter("Lamp");
        frames(editor, panel, scope, 2);
        bool keep = false;
        SUBCASE("Add a child") {
            choose(editor, panel, scope, hierarchy_panel::ADD_KEY);
            choose(editor, panel, scope, "empty");
        }
        SUBCASE("Add a root when there are no matches") {
            click(editor, panel, scope, row_point(sceneName));
            REQUIRE(selection.empty());
            cache.set_filter("Absent");
            frames(editor, panel, scope, 2);
            choose(editor, panel, scope, hierarchy_panel::ADD_KEY);
            choose(editor, panel, scope, "empty");
        }
        SUBCASE("Create empty") {
            right_click(editor, panel, scope, row_point(sceneName));
            choose(editor, panel, scope, "create_empty");
        }
        SUBCASE("Create Child") {
            right_click(editor, panel, scope, row_point("Lamp"));
            choose(editor, panel, scope, "create");
            choose(editor, panel, scope, "create_child");
        }
        SUBCASE("Create Parent keeps a filter matching its child") {
            keep = true;
            right_click(editor, panel, scope, row_point("Lamp"));
            choose(editor, panel, scope, "create");
            choose(editor, panel, scope, "create_parent");
        }
        SUBCASE("Duplicate keeps a matching filter") {
            keep = true;
            right_click(editor, panel, scope, row_point("Lamp"));
            choose(editor, panel, scope, "duplicate");
        }
        frames(editor, panel, scope, 2);
        REQUIRE(selection.size() == 1);
        const auto made = selection.primary();
        REQUIRE(made.to_string() != lamp);
        const auto entity = editor.scene().find_guid(made);
        REQUIRE_FALSE(entity.is_null());
        REQUIRE(cache.find_row(entity).has_value());
        CHECK(cache.filter() == (keep ? "Lamp" : ""));
        cache.set_filter({});
        frames(editor, panel, scope, 2);
        const auto start = cache.find_row(entity);
        const auto end = cache.find_row(entity_of(editor, tail));
        REQUIRE(start.has_value());
        REQUIRE(end.has_value());
        ImGui::GetIO().AddKeyEvent(ImGuiMod_Shift, true);
        click(editor, panel, scope, row_point("Tail"));
        ImGui::GetIO().AddKeyEvent(ImGuiMod_Shift, false);
        draw(editor, panel, scope);
        CHECK(selection.contains(made));
        CHECK(selection.size() == (*start < *end ? *end - *start : *start - *end) + 1);
        CHECK(selection.primary().to_string() == tail);
    }

    TEST_CASE("regression - #436 a visible primary copy still reveals all other copies") {
        editor_test::headless_editor editor = {};
        const auto hidden = editor.create_entity("Table");
        const auto lamp = editor.create_entity("Lamp");
        (void) editor.ok("selection.set", core::json::object({{"entities", core::json::array({hidden, lamp})}}));
        hierarchy_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 2000.0f));
        editor_test::ui_kit uiKit;
        auto &cache = panel.cache();
        cache.set_filter("Lamp");
        frames(editor, panel, scope, 2);
        REQUIRE(cache.rows().size() == 1);
        right_click(editor, panel, scope, row_point("Lamp"));
        choose(editor, panel, scope, "duplicate");
        frames(editor, panel, scope, 2);
        CHECK(cache.filter().empty());
        const auto &selection = editor.context().selection();
        REQUIRE(selection.size() == 2);
        for (const auto &guid : selection.guids()) {
            CHECK(cache.find_row(editor.scene().find_guid(guid)).has_value());
        }
    }

    TEST_CASE("regression - #436 Parent accepts large axes across rotated branches") {
        const auto check = [](f32 yaw, f32 scale, bool model) {
            CAPTURE(yaw);
            CAPTURE(scale);
            CAPTURE(model);
            editor_test::headless_editor editor = {};
            const auto branch = editor.create_entity("Branch");
            const auto prop = editor.create_entity("Prop", branch);
            const auto plane = editor.create_entity("Plane");
            const f32 half = glm::radians(yaw) * 0.5f;
            (void) editor.ok("entity.set_transform", core::json::object({
              {"entity", branch}, {"rotation", core::json::array({0, std::sin(half), 0, std::cos(half)})},
            }));
            (void) editor.ok("entity.set_transform", core::json::object({
              {"entity", prop}, {"position", core::json::array({3100, 4000, 1200})},
            }));
            (void) editor.ok("entity.set_transform", core::json::object({
              // The world Y of 0.1 is recovered by subtracting about 2000 from the group's position.
              {"entity", plane}, {"position", core::json::array({0, 0.1, 0})},
              {"scale", core::json::array({scale, model ? scale : 1.0f, scale})},
              {"rotation", model ? core::json::array({-0.70710678, 0, 0, 0.70710678}) :
                                   core::json::array({0, 0, 0, 1})},
            }));
            const auto local = [&](ecs::entity entity) {
                const auto transform = editor.scene().local_transform_of(entity);
                REQUIRE(transform.has_value());
                return transform->to_matrix();
            };
            const auto basis = local(entity_of(editor, branch));
            const auto oldProp = basis * local(entity_of(editor, prop));
            const auto oldPlane = local(entity_of(editor, plane));
            (void) editor.ok("selection.set", core::json::object({{"entities", core::json::array({plane, prop})}}));
            hierarchy_panel panel = {};
            imgui_frame_scope scope(math::vec2(1280.0f, 2000.0f));
            editor_test::ui_kit uiKit;
            frames(editor, panel, scope, 2);
            right_click(editor, panel, scope, row_point("Prop"));
            choose(editor, panel, scope, "create");
            choose(editor, panel, scope, "create_parent");
            REQUIRE(editor.context().selection().size() == 1);
            const auto group = editor.scene().find_guid(editor.context().selection().primary());
            REQUIRE(editor.scene().tree().parent_of(entity_of(editor, plane)) == group);
            const auto world = basis * local(group);
            const auto movedProp = world * local(entity_of(editor, prop));
            const auto movedPlane = world * local(entity_of(editor, plane));
            for (int axis = 0; axis < 3; ++axis) {
                CHECK(glm::length(movedPlane[axis] - oldPlane[axis]) < 1.0e-5f * glm::length(oldPlane[axis]));
                CHECK(glm::length(movedProp[axis] - oldProp[axis]) < 1.0e-5f);
            }
            CHECK(glm::length(movedProp[3] - oldProp[3]) < 1.0e-3f);
            CHECK(glm::length(movedPlane[3] - oldPlane[3]) < 1.0e-3f);
        };
        for (const f32 yaw : {30.0f, 60.0f, 90.0f}) {
            check(yaw, 100.0f, false);
            check(yaw, 1000.0f, false);
        }
        check(0.0f, 100.0f, true);
    }

    TEST_CASE("regression - #436 Parent preserves poses and order across branches in one step") {
        editor_test::headless_editor editor = {};
        const std::string first = editor.create_entity("First");
        const std::string before = editor.create_entity("Before", first);
        const std::string a = editor.create_entity("A", first);
        const std::string leaf = editor.create_entity("Leaf", a);
        const std::string after = editor.create_entity("After", first);
        const std::string second = editor.create_entity("Second");
        const std::string b = editor.create_entity("B", second);
        (void) editor.ok("entity.set_transform", core::json::object({
          {"entity", first}, {"position", core::json::array({10, 0, 0})},
          {"rotation", core::json::array({0, 1, 0, 0})}, {"scale", core::json::array({2, 3, 4})},
        }));
        (void) editor.ok("entity.set_transform", core::json::object({
          {"entity", a}, {"position", core::json::array({1, 2, 0})},
        }));
        (void) editor.ok("entity.set_transform", core::json::object({
          {"entity", second}, {"position", core::json::array({4, 0, 8})}, {"scale", core::json::array({3, 2, 1})},
        }));
        bool refuse = false;
        bool playing = false;
        SUBCASE("edit and replay") {
            CHECK_FALSE(editor.context().undo().frozen());
        }
        SUBCASE("temporary while playing") {
            (void) editor.ok("play.start");
            playing = true;
        }
        SUBCASE("crossing a rotated unequal scale would require shear") {
            (void) editor.ok("entity.set_transform", core::json::object({
              {"entity", b}, {"rotation", core::json::array({0, 0, 0.38268343, 0.92387953})},
            }));
            refuse = true;
        }
        const auto id = [&](const std::string &guid) { return entity_of(editor, guid); };
        const auto local = [&](ecs::entity entity) {
            const auto value = editor.scene().local_transform_of(entity);
            REQUIRE(value.has_value());
            return value->to_matrix();
        };
        const auto oldA = local(id(first)) * local(id(a));
        const auto oldB = local(id(second)) * local(id(b));
        (void) editor.ok("selection.set", core::json::object({{"entities", core::json::array({b, leaf, a})}}));
        hierarchy_panel panel = {};
        panel.cache().set_expanded(editor.scene(), id(first), true);
        imgui_frame_scope scope(math::vec2(1280.0f, 2000.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        const auto &tree = editor.scene().tree();
        const auto check_original = [&] {
            const auto children = tree.children_of(id(first));
            REQUIRE(children.size() == 3);
            CHECK(children[0] == id(before));
            CHECK(children[1] == id(a));
            CHECK(children[2] == id(after));
            CHECK(tree.parent_of(id(b)) == id(second));
            CHECK(tree.parent_of(id(leaf)) == id(a));
            CHECK(local(id(first)) * local(id(a)) == oldA);
            CHECK(local(id(second)) * local(id(b)) == oldB);
        };
        const usize undo = editor.context().undo().size();
        const testing::log_capture logs;
        right_click(editor, panel, scope, row_point("A"));
        choose(editor, panel, scope, "create");
        choose(editor, panel, scope, "create_parent");
        if (refuse) {
            check_original();
            CHECK(editor.context().selection().size() == 3);
            CHECK(editor.context().undo().size() == undo);
            CHECK(logs.contains(core::log_level::WARN, "world pose"));
            return;
        }
        REQUIRE(editor.context().selection().size() == 1);
        const core::uuid parent = editor.context().selection().primary();
        const auto check_group = [&] {
            const ecs::entity group = editor.scene().find_guid(parent);
            REQUIRE_FALSE(group.is_null());
            const auto siblings = tree.children_of(id(first));
            REQUIRE(siblings.size() == 3);
            CHECK(siblings[0] == id(before));
            CHECK(siblings[1] == group);
            CHECK(siblings[2] == id(after));
            const auto children = tree.children_of(group);
            REQUIRE(children.size() == 2);
            CHECK(children[0] == id(a));
            CHECK(children[1] == id(b));
            CHECK(tree.parent_of(id(leaf)) == id(a));
            const auto world = local(id(first)) * local(group);
            CHECK(glm::length(math::vec3(world[3]) - math::vec3(6.0f, 3.0f, 4.0f)) < 1.0e-4f);
            for (int column = 0; column < 4; ++column) {
                CHECK(glm::length((world * local(id(a)))[column] - oldA[column]) < 1.0e-4f);
                CHECK(glm::length((world * local(id(b)))[column] - oldB[column]) < 1.0e-4f);
            }
        };
        check_group();
        if (playing) {
            CHECK(editor.context().undo().size() == undo);
            (void) editor.ok("play.stop");
            CHECK(editor.scene().find_guid(parent).is_null());
            CHECK(editor.scene().tree().parent_of(id(b)) == id(second));
            return;
        }
        REQUIRE(editor.context().undo().size() == undo + 1);
        (void) editor.ok("history.undo");
        CHECK(editor.scene().find_guid(parent).is_null());
        check_original();
        (void) editor.ok("history.redo");
        check_group();
    }

    TEST_CASE("regression - #436 Parent occupies the selected root and leaves its child at the origin") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Unit");
        (void) editor.ok("entity.set_transform", core::json::object({
          {"entity", guid}, {"position", core::json::array({7, -8, 9})}, {"scale", core::json::array({4, 2, 1})},
        }));
        hierarchy_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 2000.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        right_click(editor, panel, scope, row_point("Unit"));
        choose(editor, panel, scope, "create");
        choose(editor, panel, scope, "create_parent");
        REQUIRE(editor.scene().roots().size() == 1);
        const auto root = editor.scene().roots().front().entity;
        const auto child = entity_of(editor, guid);
        CHECK(editor.context().selection().contains(root));
        CHECK(editor.scene().tree().parent_of(child) == root);
        const auto group = editor.scene().local_transform_of(root);
        const auto local = editor.scene().local_transform_of(child);
        REQUIRE(group.has_value());
        REQUIRE(local.has_value());
        CHECK(group->position == math::vec3(7.0f, -8.0f, 9.0f));
        CHECK(local->position == math::vec3(0.0f));
        CHECK(local->scale == math::vec3(4.0f, 2.0f, 1.0f));
    }

    TEST_CASE("regression - #436 Parent checks the stored rotation and leaves no partial history") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Child");
        const auto child = entity_of(editor, guid);
        math::transform pose = {};
        pose.position = math::vec3(2.0f, 1.0f, 3.0f);
        bool budget = false;
        SUBCASE("a loaded non-unit quaternion would change the pose when stored by the command") {
            pose.rotation = math::quat(2.0f, 0.0f, 1.0f, 0.0f);
        }
        SUBCASE("the history entry would be too large") {
            budget = true;
            editor.context().undo().set_size_limit(64);
        }
        CONJURE_REQUIRE_OK(editor.scene().set_local_transform(child, pose));
        select(editor, guid);
        hierarchy_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 2000.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        const usize history = editor.context().undo().size();
        const u64 revision = editor.context().revision();
        const testing::log_capture logs;
        right_click(editor, panel, scope, row_point("Child"));
        choose(editor, panel, scope, "create");
        choose(editor, panel, scope, "create_parent");
        REQUIRE(editor.scene().roots().size() == 1);
        CHECK(editor.scene().roots().front().entity == child);
        CHECK(editor.scene().world().entity_count() == 1);
        const auto kept = editor.scene().local_transform_of(child);
        REQUIRE(kept.has_value());
        CHECK(kept->rotation == pose.rotation);
        CHECK(kept->position == pose.position);
        CHECK(editor.context().selection().primary().to_string() == guid);
        CHECK(editor.context().undo().size() == history);
        if (budget) {
            CHECK(logs.contains(core::log_level::WARN, "exceeds the Undo budget"));
        } else {
            CHECK(editor.context().revision() == revision);
            CHECK(logs.contains(core::log_level::WARN, "world pose"));
        }
    }

    TEST_CASE("regression - #436 Parent uses the propagated worlds when large translations cancel") {
        editor_test::headless_editor editor = {};
        const auto create_at = [&](const char *name, f32 x, const std::string &parent = {}) {
            const auto guid = editor.create_entity(name, parent);
            math::transform local = {};
            local.position.x = x;
            CONJURE_REQUIRE_OK(editor.scene().set_local_transform(entity_of(editor, guid), local));
            return guid;
        };
        // A * (B * C) loses C's unit of translation. Propagation computes (A * B) * C.
        const auto chain = [&] {
            const auto a = create_at("A", -33554432.0f);
            const auto b = create_at("B", 33554432.0f, a);
            return create_at("C", 1.0f, b);
        };
        std::string other = {};
        std::string c = {};
        SUBCASE("the chain supplies the old world of a root moving between branches") {
            other = create_at("Other", 4.0f);
            c = chain();
        }
        SUBCASE("the chain supplies the basis of the group") {
            c = chain();
            other = create_at("Other", 4.0f);
        }
        const auto child = create_at("Child", 0.0f, c);
        const auto world_x = [&](ecs::entity entity) {
            const ecs::world &world = editor.scene().world();
            const auto *position = world.get<scene::world_transform>(entity);
            REQUIRE(position != nullptr);
            return position->matrix[3].x;
        };
        const auto check_positions = [&] {
            editor.pump(1);
            CHECK(world_x(entity_of(editor, child)) == 1.0f);
            CHECK(world_x(entity_of(editor, other)) == 4.0f);
        };
        check_positions();
        (void) editor.ok("selection.set", core::json::object({{"entities", core::json::array({other, child})}}));
        hierarchy_panel panel = {};
        panel.cache().reveal(editor.scene(), entity_of(editor, child));
        imgui_frame_scope scope(math::vec2(1280.0f, 2000.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        right_click(editor, panel, scope, row_point("Child"));
        choose(editor, panel, scope, "create");
        choose(editor, panel, scope, "create_parent");
        REQUIRE(editor.context().selection().size() == 1);
        const auto guid = editor.context().selection().primary();
        const auto check_group = [&] {
            check_positions();
            const auto group = editor.scene().find_guid(guid);
            REQUIRE_FALSE(group.is_null());
            CHECK(world_x(group) == 2.5f);
            CHECK(editor.scene().tree().parent_of(entity_of(editor, child)) == group);
            CHECK(editor.scene().tree().parent_of(entity_of(editor, other)) == group);
        };
        check_group();
        (void) editor.ok("history.undo");
        check_positions();
        CHECK(editor.scene().find_guid(guid).is_null());
        CHECK(editor.scene().tree().parent_of(entity_of(editor, child)) == entity_of(editor, c));
        CHECK(editor.scene().tree().parent_of(entity_of(editor, other)).is_null());
        (void) editor.ok("history.redo");
        check_group();
    }

    TEST_CASE("regression - #436 several oversized copies suggest duplicating separately") {
        editor_test::headless_editor editor = {};
        const auto first = editor.create_entity("First");
        const auto next = editor.create_entity("Next");
        auto &context = editor.context();
        (void) editor.ok("selection.set", core::json::object({{"entities", core::json::array({next, first})}}));
        context.set_unrecorded_prompt_enabled(true);
        context.undo().set_size_limit(64);
        hierarchy_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 2000.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        testing::log_capture logs;
        right_click(editor, panel, scope, row_point("First"));
        choose(editor, panel, scope, "duplicate");
        CHECK(logs.contains(core::log_level::WARN, "Duplicate one object at a time"));
        CHECK_FALSE(logs.contains(core::log_level::WARN, "batch"));
        CHECK_FALSE(context.unrecorded_prompt().has_value());
        CHECK(editor.scene().roots().size() == 2);
        CHECK(context.selection().size() == 2);
    }

    TEST_CASE("regression - #436 a late Duplicate refusal restores the scene and leaves Redo usable") {
        editor_test::headless_editor editor = {};
        const auto first = editor.create_entity("First");
        const auto other = editor.create_entity("Other");
        bool late = false;
        bool stuck = false;
        bool dirty = false;
        SUBCASE("both fit alone but together exceed the budget in a saved scene") {
            dirty = false;
        }
        SUBCASE("both fit alone but together exceed the budget in a dirty scene") {
            dirty = true;
        }
        SUBCASE("the second subtree alone exceeds the budget in a saved scene") {
            late = true;
        }
        SUBCASE("the second subtree alone exceeds the budget in a dirty scene") {
            late = true;
            dirty = true;
        }
        SUBCASE("the dispatcher could not take back the second copy") {
            late = true;
            stuck = true;
        }
        if (late) {
            for (int index = 0; index < 6; ++index) {
                (void) editor.create_entity("Leaf", other);
            }
        }
        auto &context = editor.context();
        auto &history = context.undo();
        // Measure a real copy, so that the budget lies between one and two equal-sized copies.
        (void) editor.ok("entity.duplicate", core::json::object({{"entity", first}}));
        REQUIRE(history.can_undo());
        const usize one = undo_stack::measure(*history.entries().back());
        (void) editor.ok("history.undo");
        (void) editor.ok("history.clear");
        history.set_size_limit(one + one / 2);
        (void) editor.ok("entity.rename", core::json::object({{"entity", first}, {"name", "Changed"}}));
        (void) editor.ok("history.undo");
        if (!dirty) {
            (void) editor.ok("scene.save");
        }
        REQUIRE(context.scene_dirty() == dirty);
        REQUIRE(history.size() == 1);
        REQUIRE(history.can_redo());
        const u64 historyRevision = history.revision();
        (void) editor.ok("selection.set", core::json::object({{"entities", core::json::array({other, first})}}));
        hierarchy_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 2000.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        const auto count = editor.scene().world().entity_count();
        u64 observedRevision = 0;
        bool observedDirty = !dirty;
        usize observedRoots = 0;
        const u32 client = context.events().register_client([&](const protocol_event &event) {
            if (event.name == "scene.changed") {
                observedRevision = event.data.root()["revision"].as_u64();
                observedDirty = context.scene_dirty();
                observedRoots = editor.scene().roots().size();
            }
        });
        const u64 revision = context.revision();
        testing::log_capture logs;
        if (stuck) {
            REQUIRE(context.registry().remove("entity.destroy_many"));
            logs.allow_errors();
            editor.log().allow_errors();
        }
        right_click(editor, panel, scope, row_point("First"));
        choose(editor, panel, scope, "duplicate");
        context.events().unregister_client(client);
        CHECK(context.revision() > revision);
        CHECK(observedRevision == context.revision());
        if (stuck) {
            CHECK(logs.contains(core::log_level::ERR, "after an unrecorded change"));
            CHECK(observedDirty);
            CHECK(context.scene_dirty());
            CHECK(observedRoots == editor.scene().roots().size());
            CHECK(observedRoots == 4);
            return;
        }
        CHECK(logs.contains(core::log_level::WARN, late ? "too large to undo" : "Undo budget"));
        CHECK(observedDirty == dirty);
        CHECK(observedRoots == 2);
        CHECK(context.scene_dirty() == dirty);
        CHECK(editor.scene().world().entity_count() == count);
        const auto roots = editor.scene().roots();
        REQUIRE(roots.size() == 2);
        CHECK(roots[0].entity == entity_of(editor, first));
        CHECK(roots[1].entity == entity_of(editor, other));
        REQUIRE(context.selection().size() == 2);
        CHECK(context.selection().contains(entity_of(editor, other)));
        CHECK(context.selection().primary().to_string() == first);
        CHECK(history.revision() == historyRevision);
        CHECK(history.size() == 1);
        CHECK(history.cursor() == 0);
        REQUIRE(history.can_redo());
        (void) editor.ok("history.redo");
        CHECK(editor.scene().name_of(entity_of(editor, first)).view() == "Changed");
    }

    TEST_CASE("regression - #436 a refused Parent restores the saved mark only if the inverse succeeds") {
        editor_test::headless_editor editor = {};
        const auto guid = editor.create_entity("Child");
        select(editor, guid);
        (void) editor.ok("scene.save");
        auto &context = editor.context();
        REQUIRE_FALSE(context.scene_dirty());
        const u64 historyRevision = context.undo().revision();
        REQUIRE(context.registry().remove("entity.set_parent"));
        testing::log_capture logs;
        bool stuck = false;
        SUBCASE("the empty parent is taken back") {
            CHECK(context.registry().find("entity.destroy") != nullptr);
        }
        SUBCASE("the inverse is unavailable") {
            REQUIRE(context.registry().remove("entity.destroy"));
            stuck = true;
            logs.allow_errors();
            editor.log().allow_errors();
        }
        hierarchy_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 2000.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        right_click(editor, panel, scope, row_point("Child"));
        choose(editor, panel, scope, "create");
        choose(editor, panel, scope, "create_parent");
        CHECK(context.scene_dirty() == stuck);
        CHECK(editor.scene().roots().size() == (stuck ? 2u : 1u));
        CHECK(editor.scene().tree().parent_of(entity_of(editor, guid)).is_null());
        CHECK(context.selection().primary().to_string() == guid);
        CHECK(context.undo().revision() == historyRevision);
        CHECK(logs.contains(core::log_level::ERR, "Could not roll back") == stuck);
    }

    TEST_CASE("regression - #436 Duplicate selects each topmost copy once in tree order") {
        editor_test::headless_editor editor = {};
        const auto a = editor.create_entity("First");
        const auto child = editor.create_entity("Nested", a);
        const auto b = editor.create_entity("Last");
        (void) editor.ok("selection.set", core::json::object({{"entities", core::json::array({b, child, a})}}));
        hierarchy_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 2000.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        const usize undo = editor.context().undo().size();
        right_click(editor, panel, scope, row_point("First"));
        choose(editor, panel, scope, "duplicate");
        REQUIRE(editor.context().undo().size() == undo + 1);
        CHECK(editor.scene().world().entity_count() == 6);
        const auto &selection = editor.context().selection();
        REQUIRE(selection.size() == 2);
        CHECK_FALSE(selection.contains(entity_of(editor, a)));
        CHECK_FALSE(selection.contains(entity_of(editor, b)));
        for (const auto &guid : selection.guids()) {
            if (guid != selection.primary()) {
                const auto copy = editor.scene().find_guid(guid);
                CHECK(editor.scene().tree().children_of(copy).size() == 1);
            }
        }
        CHECK(editor.scene().tree().children_of(editor.scene().find_guid(selection.primary())).empty());
        (void) editor.ok("history.undo");
        CHECK(editor.scene().world().entity_count() == 3);
    }

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    TEST_CASE("hierarchy_panel - lights hang above the ground or start at their parent's origin") {
        editor_test::headless_editor editor = {};
        const auto parent = editor.create_entity("Parent");
        hierarchy_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 2000.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        const std::string sceneName("test");
        SUBCASE("local point light") {
            right_click(editor, panel, scope, row_point("Parent"));
            choose(editor, panel, scope, "create");
            choose(editor, panel, scope, "Light");
            choose(editor, panel, scope, "Point");
            const auto children = editor.scene().tree().children_of(entity_of(editor, parent));
            REQUIRE(children.size() == 1);
            const auto pose = editor.scene().local_transform_of(children.front());
            REQUIRE(pose.has_value());
            CHECK(pose->position == math::vec3(0.0f));
        }
        SUBCASE("scene row") {
            right_click(editor, panel, scope, row_point(sceneName));
            f32 height = 0.0f;
            SUBCASE("sprite") {
                choose(editor, panel, scope, "Sprite");
                height = 0.5f;
            }
            SUBCASE("point light") {
                choose(editor, panel, scope, "Light");
                choose(editor, panel, scope, "Point");
                height = 2.0f;
            }
            SUBCASE("spot light") {
                choose(editor, panel, scope, "Light");
                choose(editor, panel, scope, "Spot");
                height = 2.0f;
            }
            REQUIRE(editor.scene().roots().size() == 2);
            const auto pose = editor.scene().local_transform_of(editor.scene().roots().back().entity);
            REQUIRE(pose.has_value());
            CHECK(pose->position == math::vec3(0.0f, height, 0.0f));
        }
    }

    TEST_CASE("hierarchy_panel - Create on a row parents a kind and the scene row makes a root") {
        editor_test::headless_editor editor = {};
        const auto root = editor.create_entity("Root");
        hierarchy_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 2000.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        SUBCASE("row") {
            right_click(editor, panel, scope, row_point("Root"));
            choose(editor, panel, scope, "create");
            choose(editor, panel, scope, "Camera");
            const auto children = editor.scene().tree().children_of(entity_of(editor, root));
            REQUIRE(children.size() == 1);
            CHECK(editor.context().selection().contains(children.front()));
            CHECK(panel.cache().is_expanded(editor.scene(), entity_of(editor, root)));
            const auto pose = editor.scene().local_transform_of(children.front());
            REQUIRE(pose.has_value());
            CHECK(pose->position == math::vec3(0.0f));
        }
        SUBCASE("scene") {
            const std::string name("test");
            right_click(editor, panel, scope, row_point(name));
            choose(editor, panel, scope, "Sprite");
            REQUIRE(editor.scene().roots().size() == 2);
            CHECK(editor.context().selection().contains(editor.scene().roots().back().entity));
        }
        (void) editor.ok("history.undo");
        CHECK(editor.scene().world().entity_count() == 1);
    }
#endif

    TEST_CASE("hierarchy_panel - the context menu acts on its row in sentence case, each item one command") {
        editor_test::headless_editor editor = {};
        const std::string root = editor.create_entity("Root");
        const std::string child = editor.create_entity("Child", root);
        const std::string other = editor.create_entity("Other");
        hierarchy_panel panel = {};
        panel.cache().set_expanded(editor.scene(), entity_of(editor, root), true);
        imgui_frame_scope scope(math::vec2(1280.0f, 2000.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        const u32 warnings = editor.log().count(core::log_level::WARN);

        // A right click on a row the selection does not hold selects it and opens the menu there.
        right_click(editor, panel, scope, row_point("Child"));
        CHECK(editor.context().selection().primary().to_string() == child);
        const auto &create = CONJURE_REQUIRE_NOT_NULL(record().find("create"));
        CHECK(create.kind == kit::widget_kind::MENU);
        CHECK(record().text_of(create) == "Create");
        const auto &remove = CONJURE_REQUIRE_NOT_NULL(record().find("delete"));
        CHECK(remove.text == kit::colours_of(kit::tone::ERR).text);
        CHECK(record().find("enabled") == nullptr);
        const std::array<std::string_view, 8> labels = {
            "Copy", "Cut", "Paste", "Duplicate", "Rename", "Focus", "Move to root", "Delete",
        };
        for (const std::string_view label : labels) {
            CAPTURE(label);
            bool found = false;
            for (const kit::record_item &item : record().items()) {
                const bool menuItem = item.kind == kit::widget_kind::MENU_ITEM;
                found = found || (menuItem && record().text_of(item).starts_with(label));
            }
            CHECK(found);
        }
        choose(editor, panel, scope, "create");
        CHECK(record().text_of(CONJURE_REQUIRE_NOT_NULL(record().find("create_parent"))) == "Parent");
        CHECK(record().text_of(CONJURE_REQUIRE_NOT_NULL(record().find("create_child"))) == "Child");
        choose(editor, panel, scope, "create_child");
        const auto children = editor.scene().tree().children_of(entity_of(editor, child));
        REQUIRE(children.size() == 1);
        CHECK(editor.context().selection().contains(children.front()));
        CHECK(panel.cache().is_expanded(editor.scene(), entity_of(editor, child)));
        CHECK(editor.scene().is_enabled(entity_of(editor, child)));

        right_click(editor, panel, scope, row_point("Child"));
        choose(editor, panel, scope, "focus");
        right_click(editor, panel, scope, row_point("Child"));
        choose(editor, panel, scope, "rename");
        CHECK(panel.is_renaming());
        // The field takes the keyboard in the frame after the menu closed; Escape then ends the rename unchanged.
        frames(editor, panel, scope, 2);
        press(editor, panel, scope, ImGuiKey_Escape);
        frames(editor, panel, scope, 2);
        CHECK_FALSE(panel.is_renaming());
        CHECK(editor.scene().name_of(entity_of(editor, child)).view() == "Child");

        right_click(editor, panel, scope, row_point("Child"));
        choose(editor, panel, scope, "move_to_root");
        CHECK(editor.scene().tree().parent_of(entity_of(editor, child)).is_null());
        // A root has no Move to root. Its copy goes after it, so its own row is still the first named Other.
        right_click(editor, panel, scope, row_point("Other"));
        CHECK(record().find("move_to_root") == nullptr);
        const usize roots = editor.scene().roots().size();
        choose(editor, panel, scope, "duplicate");
        CHECK(editor.scene().roots().size() == roots + 1);
        right_click(editor, panel, scope, row_point("Other"));
        CHECK(editor.context().selection().primary().to_string() == other);
        choose(editor, panel, scope, "delete");
        CHECK(entity_of(editor, other).is_null());
        CHECK(editor.log().count(core::log_level::WARN) == warnings);

        // Create empty on the scene's row makes a root.
        const std::string sceneName("test");
        const usize rootsBefore = editor.scene().roots().size();
        right_click(editor, panel, scope, row_point(sceneName));
        CHECK(record().find("duplicate") == nullptr);
        choose(editor, panel, scope, "create_empty");
        CHECK(editor.scene().roots().size() == rootsBefore + 1);
        CHECK(editor.context().selection().contains(editor.scene().roots().back().entity));
    }

    TEST_CASE("hierarchy_panel - object Copy and Cut paste as children or at the scene root") {
        editor_test::headless_editor editor = {};
        const auto box = editor.create_entity("Box");
        const auto book = editor.create_entity("Book");
        hierarchy_panel panel = {};
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        editor_ui_test::use_panel_clipboard("notes about the \"format\" of conjure.objects");
        frames(editor, panel, scope, 2);
        click(editor, panel, scope, row_point("Box"));
        right_click(editor, panel, scope, row_point("Book"));
        const auto &paste = CONJURE_REQUIRE_NOT_NULL(record().find("paste"));
        CHECK(paste.has(kit::item_state_flags::DISABLED));
        const auto before = editor.context().undo().size();
        bool cut = false;
        bool root = false;
        bool blank = false;
        SUBCASE("copy under an explicit parent") {}
        SUBCASE("cut under an explicit parent") {
            cut = true;
        }
        SUBCASE("paste at the scene row") {
            root = true;
        }
        SUBCASE("paste below all the rows") {
            root = true;
            blank = true;
        }
        choose(editor, panel, scope, cut ? "cut" : "copy");
        REQUIRE(editor.context().undo().size() == before);
        REQUIRE(editor.scene().roots().size() == 2);
        REQUIRE(kit::clipboard_text().find("conjure.objects") != std::string::npos);
        auto target = row_point("Box");
        if (root) {
            target = blank ? row_point("Book") + math::vec2(0.0f, 100.0f) : row_point("test");
        }
        right_click(editor, panel, scope, target);
        choose(editor, panel, scope, "paste");
        const auto placed = editor.scene().find_guid(editor.context().selection().primary());
        REQUIRE_FALSE(placed.is_null());
        CHECK(editor.scene().name_of(placed).view() == "Book");
        CHECK((placed == entity_of(editor, book)) == cut);
        const auto parent = root ? ecs::NULL_ENTITY : entity_of(editor, box);
        CHECK(editor.scene().tree().parent_of(placed) == parent);
        CHECK(editor.context().undo().size() == before + 1);
        (void) editor.ok("history.undo");
        CHECK(editor.scene().roots().size() == 2);
        CHECK(editor.scene().tree().parent_of(entity_of(editor, book)).is_null());
    }

    TEST_CASE("hierarchy_panel - the tree owns object shortcuts and a rename keeps text shortcuts") {
        editor_test::headless_editor editor = {};
        const auto parent = editor.create_entity("Shelf");
        const auto first = editor.create_entity("Book", parent);
        select(editor, first);
        hierarchy_panel panel = {};
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        editor_ui_test::use_panel_clipboard("");
        ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        frames(editor, panel, scope, 3);
        click(editor, panel, scope, row_point("Book"));
        const auto chord = [&](ImGuiKey key) {
            ImGui::GetIO().AddKeyEvent(ctrl_modifier(), true);
            draw(editor, panel, scope);
            press(editor, panel, scope, key);
            ImGui::GetIO().AddKeyEvent(ctrl_modifier(), false);
            draw(editor, panel, scope);
        };
        SUBCASE("paste a sibling even with a different primary") {
            chord(ImGuiKey_C);
            REQUIRE(kit::clipboard_text().find("conjure.objects") != std::string::npos);
            click(editor, panel, scope, row_point("Shelf"));
            chord(ImGuiKey_V);
            const auto siblings = editor.scene().tree().children_of(entity_of(editor, parent));
            REQUIRE(siblings.size() == 2);
            CHECK(siblings[0] == entity_of(editor, first));
            CHECK(siblings[1] == editor.scene().find_guid(editor.context().selection().primary()));
        }
        SUBCASE("Cut then paste by menu") {
            chord(ImGuiKey_X);
            REQUIRE_FALSE(entity_of(editor, first).is_null());
            right_click(editor, panel, scope, row_point("test"));
            choose(editor, panel, scope, "paste");
            CHECK(editor.scene().tree().parent_of(entity_of(editor, first)).is_null());
            CHECK(editor.scene().roots().size() == 2);
        }
        SUBCASE("rename") {
            panel.begin_rename(editor.context(), entity_of(editor, first));
            frames(editor, panel, scope, 3);
            chord(ImGuiKey_C);
            CHECK(kit::clipboard_text().find("conjure.objects") == std::string::npos);
            chord(ImGuiKey_X);
            CHECK(kit::clipboard_text().find("conjure.objects") == std::string::npos);
        }
    }

    TEST_CASE("hierarchy_panel - a menu paste checks its clipboard and its original target again") {
        editor_test::headless_editor editor = {};
        const auto tree = editor.create_entity("Tree");
        const auto pot = editor.create_entity("Pot");
        hierarchy_panel panel = {};
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        editor_ui_test::use_panel_clipboard("");
        frames(editor, panel, scope, 2);
        right_click(editor, panel, scope, row_point("Tree"));
        choose(editor, panel, scope, "copy");
        right_click(editor, panel, scope, row_point("Pot"));
        REQUIRE(record().find("paste") != nullptr);
        SUBCASE("changed clipboard") {
            const auto copy = editor.ok("entity.copy", core::json::object({{"entities", core::json::array({pot})}}));
            kit::set_clipboard_text(copy.to_string());
            choose(editor, panel, scope, "paste");
        }
        SUBCASE("same guid on a replacement object") {
            (void) editor.ok("entity.destroy", core::json::object({{"entity", pot}}));
            (void) editor.ok("entity.create", core::json::object({{"guid", pot}, {"name", "New"}}));
            draw(editor, panel, scope);
            CHECK(record().find("paste") == nullptr);
        }
        CHECK(editor.scene().tree().children_of(entity_of(editor, pot)).empty());
        CHECK(editor.scene().tree().parent_of(entity_of(editor, tree)).is_null());
        CHECK(editor.scene().roots().size() == 2);
    }

    TEST_CASE("hierarchy_panel - the keyboard moves the selection, Shift extends it, Delete destroys it") {
        editor_test::headless_editor editor = {};
        std::array<std::string, 4> guids = {};
        for (usize index = 0; index < guids.size(); ++index) {
            guids[index] = editor.create_entity(std::string("Key") + std::to_string(index));
        }
        hierarchy_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 2000.0f));
        editor_test::ui_kit uiKit;
        ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        frames(editor, panel, scope, 2);
        click(editor, panel, scope, row_point("Key0"));
        scope.set_mouse(math::vec2(900.0f, 900.0f), false);
        draw(editor, panel, scope);
        press(editor, panel, scope, ImGuiKey_DownArrow);
        CHECK(editor.context().selection().primary().to_string() == guids[1]);
        CHECK(editor.context().selection().size() == 1);
        ImGui::GetIO().AddKeyEvent(ImGuiMod_Shift, true);
        draw(editor, panel, scope);
        press(editor, panel, scope, ImGuiKey_DownArrow);
        ImGui::GetIO().AddKeyEvent(ImGuiMod_Shift, false);
        draw(editor, panel, scope);
        CHECK(editor.context().selection().size() == 2);
        CHECK(editor.context().selection().primary().to_string() == guids[2]);
        press(editor, panel, scope, ImGuiKey_Delete);
        frames(editor, panel, scope, 2);
        CHECK(entity_of(editor, guids[1]).is_null());
        CHECK(entity_of(editor, guids[2]).is_null());
        CHECK_FALSE(entity_of(editor, guids[0]).is_null());
        CHECK_FALSE(entity_of(editor, guids[3]).is_null());
    }

    TEST_CASE("hierarchy_panel - no key lands on the scene's row: Up, Home, Page Up and Left keep the first root") {
        editor_test::headless_editor editor = {};
        const std::string alpha = editor.create_entity("Alpha");
        const std::string bravo = editor.create_entity("Bravo");
        const std::string charlie = editor.create_entity("Charlie");
        hierarchy_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 2000.0f));
        editor_test::ui_kit uiKit;
        ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        frames(editor, panel, scope, 2);
        const selection_set &selection = editor.context().selection();
        const auto pointer_away = [&] {
            scope.set_mouse(math::vec2(900.0f, 1900.0f), false);
            draw(editor, panel, scope);
        };
        // Up from the first root keeps it selected, as Page Up, Home and Left on it (its parent is the scene's row) do.
        for (const ImGuiKey key : {ImGuiKey_UpArrow, ImGuiKey_PageUp, ImGuiKey_LeftArrow, ImGuiKey_Home}) {
            CAPTURE(ImGui::GetKeyName(key));
            click(editor, panel, scope, row_point("Alpha"));
            pointer_away();
            press(editor, panel, scope, key);
            CHECK(selection.size() == 1);
            CHECK(selection.primary().to_string() == alpha);
        }
        // Home and Page Up from the last root go to the first.
        for (const ImGuiKey key : {ImGuiKey_Home, ImGuiKey_PageUp}) {
            CAPTURE(ImGui::GetKeyName(key));
            click(editor, panel, scope, row_point("Charlie"));
            pointer_away();
            press(editor, panel, scope, key);
            CHECK(selection.size() == 1);
            CHECK(selection.primary().to_string() == alpha);
        }
        // Shift+Home and Shift+Page Up from the last root select the range to the first.
        for (const ImGuiKey key : {ImGuiKey_Home, ImGuiKey_PageUp}) {
            CAPTURE(ImGui::GetKeyName(key));
            click(editor, panel, scope, row_point("Charlie"));
            pointer_away();
            ImGui::GetIO().AddKeyEvent(ImGuiMod_Shift, true);
            draw(editor, panel, scope);
            press(editor, panel, scope, key);
            ImGui::GetIO().AddKeyEvent(ImGuiMod_Shift, false);
            draw(editor, panel, scope);
            CHECK(selection.size() == 3);
            CHECK(selection.primary().to_string() == alpha);
            CHECK(selection.contains(*core::uuid::parse(bravo)));
            CHECK(selection.contains(*core::uuid::parse(charlie)));
        }
        // A click on the scene's row still clears the selection.
        const std::string_view sceneName = "test";
        click(editor, panel, scope, row_point(sceneName));
        CHECK(selection.empty());
    }

    TEST_CASE("hierarchy_panel - type icons, an unnamed entity's short guid, counts, pins and their hints") {
        editor_test::headless_editor editor = {};
        const std::string parent = editor.create_entity("Parent");
        (void) editor.create_entity("One", parent);
        (void) editor.create_entity("Two", parent);
        const std::string plain = editor.create_entity("Plain");
        const std::string values = editor.create_entity("Values");
        const std::string family = editor.create_entity("Family");
        (void) editor.create_entity("Kid", family);
        const std::string unnamed = editor.create_entity("Nameless");
        // entity.rename refuses an empty name; an entity can still have none (a module's, an archive's).
        CONJURE_REQUIRE_OK(editor.scene().set_name(entity_of(editor, unnamed), core::string_id()));
        hierarchy_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 2000.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        // A group of children shows its count after its name; an entity without children none.
        CHECK(record().text_of(row_of("Parent")) == "Parent 2");
        CHECK(record().text_of(row_of("Plain")) == "Plain");
        // An unnamed entity reads as its guid's first group and an ellipsis, as the Persist panel words it.
        CHECK(row_named(unnamed.substr(0, 8) + "\xE2\x80\xA6") != nullptr);

        (void) editor.ok("play.start");
        (void) editor.ok("play.persist", core::json::object({{"entity", values}, {"path", "transform.position"}}));
        (void) editor.ok("play.persist", core::json::object({{"entity", values}, {"path", "transform.scale"}}));
        (void) editor.ok("play.persist", core::json::object({{"entity", family}, {"children", true}}));
        frames(editor, panel, scope, 2);
        // editor UX round 2, item 15: no pin text after the name, the child count kept ("Family 1").
        CHECK(record().text_of(row_of("Values")) == "Values");
        CHECK(record().text_of(row_of("Family")) == "Family 1");
        // editor UX round 2, item 15: resting on the pin's column explains it, after ImGui's tooltip delay; on the
        // name, nothing.
        constexpr std::string_view valuesHint = "Pinned: kept when play stops";
        const kit::rect valuesRow = row_of("Values").bounds;
        scope.set_mouse(marker_columns(valuesRow).pin.centre(), false);
        frames(editor, panel, scope, 40);
        CHECK(label_shown(valuesHint));
        scope.set_mouse(math::vec2(valuesRow.min.x + 60.0f, valuesRow.centre().y), false);
        frames(editor, panel, scope, 40);
        CHECK_FALSE(label_shown(valuesHint));
        (void) editor.ok("play.stop");
        (void) plain;
    }

    TEST_CASE("hierarchy_panel - its footer counts the scene's entities and the selection") {
        editor_test::headless_editor editor = {};
        const std::string first = editor.create_entity("First");
        (void) editor.create_entity("Second");
        hierarchy_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 2000.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        const std::string entities = std::to_string(editor.scene().guids().size()) + " entities";
        CHECK(label_shown(entities));
        CHECK_FALSE(label_shown("1 selected"));
        select(editor, first);
        frames(editor, panel, scope, 2);
        CHECK(label_shown("1 selected"));
    }

    TEST_CASE("hierarchy_panel - the filter keeps matches and their ancestors, and with none one click clears it") {
        editor_test::headless_editor editor = {};
        const std::string root = editor.create_entity("Root");
        (void) editor.create_entity("Needle", root);
        (void) editor.create_entity("Hay");
        hierarchy_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 2000.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        // Applied as it is typed (a live field), and kept by Enter.
        const std::string filterKey = "##" + std::string(hierarchy_panel::FILTER_KEY);
        REQUIRE(record().find(filterKey) != nullptr);
        ImGui::ActivateItemByID(field_of(hierarchy_panel::FILTER_KEY));
        frames(editor, panel, scope, 2);
        ImGui::GetIO().AddInputCharactersUTF8("needle");
        frames(editor, panel, scope, 2);
        CHECK(panel.cache().filter() == "needle");
        CHECK(row_named("Hay") == nullptr);
        press(editor, panel, scope, ImGuiKey_Enter);
        frames(editor, panel, scope, 2);
        CHECK(panel.cache().filter() == "needle");
        REQUIRE(panel.cache().rows().size() == 2);
        CHECK(row_named("Hay") == nullptr);
        CHECK(row_named("Needle") != nullptr);

        // Nothing matching: the empty state, whose action clears the filter.
        panel.cache().set_filter("zzz");
        ImGui::ActivateItemByID(field_of(hierarchy_panel::FILTER_KEY));
        frames(editor, panel, scope, 2);
        ImGui::GetIO().AddInputCharactersUTF8("zzz");
        draw(editor, panel, scope);
        press(editor, panel, scope, ImGuiKey_Enter);
        frames(editor, panel, scope, 2);
        const kit::record_item *empty = record().find(hierarchy_panel::NO_MATCH_KEY);
        REQUIRE(empty != nullptr);
        CHECK(record().text_of(*empty) == "No entities match the filter");
        choose(editor, panel, scope, "action");
        frames(editor, panel, scope, 2);
        CHECK(panel.cache().filter().empty());
        CHECK(row_named("Hay") != nullptr);
        // The field shows the filter whoever set it: emptied with it (its placeholder), and what the cache was given.
        CHECK(record().text_of(*record().find(filterKey)) == "Search entities");
        panel.cache().set_filter("hay");
        frames(editor, panel, scope, 2);
        CHECK(record().text_of(*record().find(filterKey)) == "hay");
    }

    TEST_CASE("hierarchy_panel - Escape in the filter puts back the filter from before the edit, the rows with it") {
        editor_test::headless_editor editor = {};
        (void) editor.create_entity("Needle");
        (void) editor.create_entity("Hay");
        hierarchy_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 2000.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        // Typed into, the rows narrow; Escape takes the typing back, as the stock field did.
        ImGui::ActivateItemByID(field_of(hierarchy_panel::FILTER_KEY));
        frames(editor, panel, scope, 2);
        ImGui::GetIO().AddInputCharactersUTF8("nee");
        frames(editor, panel, scope, 2);
        REQUIRE(panel.cache().filter() == "nee");
        REQUIRE(row_named("Hay") == nullptr);
        press(editor, panel, scope, ImGuiKey_Escape);
        frames(editor, panel, scope, 2);
        CHECK(panel.cache().filter().empty());
        CHECK(row_named("Hay") != nullptr);
        CHECK(row_named("Needle") != nullptr);
        // From a filter that was set: Escape goes back to it, not to nothing.
        panel.cache().set_filter("hay");
        frames(editor, panel, scope, 2);
        ImGui::ActivateItemByID(field_of(hierarchy_panel::FILTER_KEY));
        ImGui::GetCurrentContext()->NavNextActivateFlags = ImGuiActivateFlags_PreferInput;
        frames(editor, panel, scope, 2);
        ImGui::GetIO().AddInputCharactersUTF8("needle");
        frames(editor, panel, scope, 2);
        REQUIRE(panel.cache().filter() == "needle");
        press(editor, panel, scope, ImGuiKey_Escape);
        frames(editor, panel, scope, 2);
        CHECK(panel.cache().filter() == "hay");
        CHECK(row_named("Needle") == nullptr);
        CHECK(row_named("Hay") != nullptr);
    }

    TEST_CASE("hierarchy_panel - the filter's band is the mockup's: 28 px tall, 8 below, 6 above the tree, no rule") {
        // The phase 3 checkpoint: the field sat at 99..125 (26 px) over a line2 rule, the tree at 132; the mockup draws
        // it at 105..133 (its 26 px box plus the border of content-box sizing) and the tree from 139, with no rule.
        editor_test::headless_editor editor = {};
        (void) editor.create_entity("Thing");
        hierarchy_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        for (const f32 scale : {1.0f, 1.5f}) {
            CAPTURE(scale);
            uiKit.kit().apply_theme(editor.context().themes().active(), scale);
            frames(editor, panel, scope, 3);
            const kit::record_item *band = record().find("filter_strip");
            const kit::record_item *field = record().find("##" + std::string(hierarchy_panel::FILTER_KEY));
            REQUIRE(band != nullptr);
            REQUIRE(field != nullptr);
            CHECK(field->kind == kit::widget_kind::SEARCH_FIELD);
            // 28 at 100 %: the 26 px box and its two 1 px lines, each scaled and snapped as the kit's metrics are.
            const kit::token_set &tokens = uiKit.kit().tokens();
            const f32 height = tokens.px(kit::metric::CONTROL_HEIGHT) + 2.0f * tokens.px(kit::metric::LINE_WIDTH);
            if (scale == 1.0f) {
                CHECK(height == doctest::Approx(28.0f));
            }
            CHECK(field->bounds.height() == doctest::Approx(height));
            CHECK(field->bounds.min.y - band->bounds.min.y == doctest::Approx(tokens.px(kit::metric::PAD_SEARCH)));
            CHECK(field->bounds.min.x - band->bounds.min.x == doctest::Approx(tokens.px(kit::metric::PAD_CONTROL)));
            CHECK(band->bounds.max.x - field->bounds.max.x == doctest::Approx(tokens.px(kit::metric::PAD_CONTROL)));
            // The tree's window starts right under the band, 6 below the field.
            const kit::record_item *tree = record().find(hierarchy_panel::TREE_KEY);
            REQUIRE(tree != nullptr);
            CHECK(tree->bounds.min.y == doctest::Approx(band->bounds.max.y));
            CHECK(tree->bounds.min.y - field->bounds.max.y == doctest::Approx(tokens.px(kit::metric::GAP_ROW)));
            // No rule under the strip: nothing in line2 across the band.
            const ImGuiWindow *content = editor_test::find_window_containing("Hierarchy/##panel_content");
            REQUIRE(content != nullptr);
            const ImU32 rule = packed(token(kit::colour_token::LINE2));
            usize ruled = 0;
            for (const ImDrawVert &vertex : content->ParentWindow->DrawList->VtxBuffer) {
                const bool inBand = vertex.pos.y >= band->bounds.min.y && vertex.pos.y <= band->bounds.max.y + 1.0f;
                ruled += vertex.col == rule && inBand ? 1 : 0;
            }
            CHECK(ruled == 0);
        }
    }

    TEST_CASE("hierarchy_panel - the markers' hint says what the pin and the dot mean") {
        editor_test::headless_editor editor = {};
        const std::string whole = editor.create_entity("Whole");
        const std::string family = editor.create_entity("Family");
        (void) editor.create_entity("Kid", family);
        const std::string one = editor.create_entity("One");
        const std::string two = editor.create_entity("Two");
        const std::string touched = editor.create_entity("Touched");
        const std::string partly = editor.create_entity("Partly");
        hierarchy_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 2000.0f));
        editor_test::ui_kit uiKit;
        (void) editor.ok("play.start");
        (void) editor.ok("play.persist", core::json::object({{"entity", whole}}));
        (void) editor.ok("play.persist", core::json::object({{"entity", family}, {"children", true}}));
        (void) editor.ok("play.persist", core::json::object({{"entity", one}, {"path", "transform.position"}}));
        (void) editor.ok("play.persist", core::json::object({{"entity", two}, {"path", "transform.position"}}));
        (void) editor.ok("play.persist", core::json::object({{"entity", two}, {"path", "transform.scale"}}));
        const core::json::document moved = core::json::array({1.0f, 2.0f, 3.0f});
        (void) editor.ok(
          "component.set",
          core::json::object({{"entity", two}, {"path", "transform.position"}, {"value", moved}})
        );
        (void) editor.ok(
          "component.set",
          core::json::object({{"entity", touched}, {"path", "transform.position"}, {"value", moved}})
        );
        // Partly: its position pinned, its scale changed as well.
        (void) editor.ok("play.persist", core::json::object({{"entity", partly}, {"path", "transform.position"}}));
        (void) editor.ok(
          "component.set",
          core::json::object({{"entity", partly}, {"path", "transform.position"}, {"value", moved}})
        );
        (void) editor.ok(
          "component.set",
          core::json::object({{"entity", partly}, {"path", "transform.scale"}, {"value", moved}})
        );
        frames(editor, panel, scope, 2);
        const auto hint_over = [&](std::string_view name) -> std::string {
            // editor UX round 2, item 15: on the row's pin column, which every row keeps in play.
            scope.set_mouse(marker_columns(row_of(name).bounds).pin.centre(), false);
            frames(editor, panel, scope, 40);
            for (const kit::record_item &item : record().items()) {
                if (item.kind != kit::widget_kind::LABEL) {
                    continue;
                }
                const std::string_view text = record().text_of(item);
                if (text.starts_with("Pinned:") || text.starts_with("Changed in play")) {
                    return std::string(text);
                }
            }
            return {};
        };
        // editor UX round 2, item 15: one hint for every pin, whatever it keeps; the dot's when a change is kept by no
        // pin; and a change every pin keeps says so (Two's position change is pinned: no dot).
        CHECK(hint_over("Whole") == "Pinned: kept when play stops");
        CHECK(hint_over("Family") == "Pinned: kept when play stops");
        CHECK(hint_over("One") == "Pinned: kept when play stops");
        CHECK(hint_over("Two") == "Changed in play, every change pinned");
        CHECK(vertices_in(token(kit::colour_token::PLAY), row_of("Two").bounds) == 0);
        CHECK(hint_over("Touched") == "Changed in play, not pinned");
        CHECK(hint_over("Partly") == "Pinned: kept when play stops. Changed in play, not pinned");
        CHECK(vertices_in(token(kit::colour_token::PLAY), row_of("Partly").bounds) > 0);
        (void) editor.ok("play.stop");
    }

    TEST_CASE("hierarchy_panel - the dot is hidden when every change is pinned") {
        // editor UX round 2, item 15 (spec Checks): the dot shows only while a change of the play session is kept by no
        // pin; the pin that keeps it hides it, a change outside every pin brings it back.
        editor_test::headless_editor editor = {};
        const std::string cell = editor.create_entity("Cell");
        const std::string board = editor.create_entity("Board");
        const std::string piece = editor.create_entity("Piece", board);
        hierarchy_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 2000.0f));
        editor_test::ui_kit uiKit;
        // Selected to reveal Piece, then cleared: a selected row draws its markers in accentText.
        select(editor, piece);
        frames(editor, panel, scope, 2);
        (void) editor.ok("selection.clear");
        frames(editor, panel, scope, 2);
        const auto dot_shown = [&](std::string_view name) {
            const kit::rect bounds = row_of(name).bounds;
            const bool drawn = vertices_in(token(kit::colour_token::PLAY), bounds) > 0;
            if (drawn) {
                CHECK(drawn_inside(token(kit::colour_token::PLAY), bounds, marker_columns(bounds).dot));
            }
            return drawn;
        };
        const auto move = [&](const std::string &guid, std::string_view member, core::json::document value) {
            core::json::document args = core::json::object({{"entity", guid}});
            args.set(member, value);
            (void) editor.ok("entity.set_transform", std::move(args));
            draw(editor, panel, scope);
        };
        (void) editor.ok("play.start");
        draw(editor, panel, scope);
        CHECK_FALSE(dot_shown("Cell"));

        // A move (entity.set_transform of the position, as an agent or the Inspector sends it): the dot.
        move(cell, "position", core::json::array({1.0f, 0.0f, 0.0f}));
        CHECK(dot_shown("Cell"));
        // Its position pinned (the Inspector's Alt+click): every change is kept, the dot goes, the pin shows.
        (void) editor.ok("play.persist", core::json::object({{"entity", cell}, {"path", "transform.position"}}));
        draw(editor, panel, scope);
        CHECK_FALSE(dot_shown("Cell"));
        CHECK(vertices_in(token(kit::colour_token::PERSIST), row_of("Cell").bounds) > 0);
        // A turn no pin keeps: the dot again, beside the pin.
        move(cell, "rotation", core::json::array({0.0f, 0.70710677f, 0.0f, 0.70710677f}));
        CHECK(dot_shown("Cell"));
        // The whole transform pinned keeps both.
        (void) editor.ok("play.persist", core::json::object({{"entity", cell}, {"component", "transform"}}));
        draw(editor, panel, scope);
        CHECK_FALSE(dot_shown("Cell"));

        // A child moved under a parent pinned with its children: kept by the parent's pin, no dot on either row.
        move(piece, "position", core::json::array({0.0f, 2.0f, 0.0f}));
        CHECK(dot_shown("Piece"));
        (void) editor.ok("play.persist", core::json::object({{"entity", board}, {"children", true}}));
        draw(editor, panel, scope);
        CHECK_FALSE(dot_shown("Piece"));
        CHECK_FALSE(dot_shown("Board"));
        (void) editor.ok("play.stop");
        draw(editor, panel, scope);
        CHECK_FALSE(dot_shown("Cell"));
    }

    TEST_CASE("hierarchy_panel - pins and dots keep their columns down the tree in play") {
        // editor UX round 2, item 15: in play every row keeps the dot's column at its right edge and the pin's just
        // left of it, filled or not, so pins and dots line up whatever the row's depth, count or name; the child count
        // stays, left of them. While editing no row reserves them.
        editor_test::headless_editor editor = {};
        const std::string parent = editor.create_entity("Parent");
        const std::string middle = editor.create_entity("Middle", parent);
        const std::string leaf = editor.create_entity("Leaf", middle);
        const std::string loose = editor.create_entity("Loose");
        hierarchy_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 2000.0f));
        editor_test::ui_kit uiKit;
        // Selected to reveal Leaf, then cleared: a selected row draws its markers in accentText.
        select(editor, leaf);
        frames(editor, panel, scope, 2);
        (void) editor.ok("selection.clear");
        frames(editor, panel, scope, 2);
        CHECK(record().text_of(row_of("Parent")) == "Parent 1");

        (void) editor.ok("play.start");
        (void) editor.ok("play.persist", core::json::object({{"entity", parent}}));
        (void) editor.ok("play.persist", core::json::object({{"entity", leaf}, {"path", "transform.scale"}}));
        for (const std::string &guid : {middle, leaf, loose}) {
            (void) editor.ok(
              "entity.set_transform",
              core::json::object({{"entity", guid}, {"position", core::json::array({3.0f, 0.0f, 0.0f})}})
            );
        }
        frames(editor, panel, scope, 2);
        // The child count stays in play, beside the markers.
        CHECK(record().text_of(row_of("Parent")) == "Parent 1");
        CHECK(record().text_of(row_of("Middle")) == "Middle 1");
        const theme_colour persist = token(kit::colour_token::PERSIST);
        const theme_colour play = token(kit::colour_token::PLAY);
        // Parent: the pin alone; Middle and Loose: the dot alone; Leaf: both (its scale is pinned, its move is not).
        const std::optional<kit::rect> parentPin = drawn_in(persist, row_of("Parent").bounds);
        const std::optional<kit::rect> leafPin = drawn_in(persist, row_of("Leaf").bounds);
        const std::optional<kit::rect> middleDot = drawn_in(play, row_of("Middle").bounds);
        const std::optional<kit::rect> leafDot = drawn_in(play, row_of("Leaf").bounds);
        const std::optional<kit::rect> looseDot = drawn_in(play, row_of("Loose").bounds);
        REQUIRE(parentPin.has_value());
        REQUIRE(leafPin.has_value());
        REQUIRE(middleDot.has_value());
        REQUIRE(leafDot.has_value());
        REQUIRE(looseDot.has_value());
        CHECK_FALSE(drawn_in(play, row_of("Parent").bounds).has_value());
        CHECK_FALSE(drawn_in(persist, row_of("Middle").bounds).has_value());
        CHECK(row_of("Parent").bounds.min.x == row_of("Leaf").bounds.min.x);
        // The same columns at depth 0, 1 and 2.
        CHECK(parentPin->min.x == doctest::Approx(leafPin->min.x));
        CHECK(parentPin->max.x == doctest::Approx(leafPin->max.x));
        CHECK(middleDot->min.x == doctest::Approx(leafDot->min.x));
        CHECK(looseDot->min.x == doctest::Approx(leafDot->min.x));
        CHECK(leafPin->max.x < leafDot->min.x);
        const kit::tree_row_parts columns = marker_columns(row_of("Leaf").bounds);
        CHECK(drawn_inside(persist, row_of("Parent").bounds, columns.pin));
        CHECK(drawn_inside(play, row_of("Middle").bounds, columns.dot));
        // The count's glyphs lie left of the pin's column.
        const kit::rect parentRow = row_of("Parent").bounds;
        const kit::rect rightOfPin = kit::rect{
          math::vec2(columns.pin.min.x - 1.0f, parentRow.min.y),
          math::vec2(parentRow.max.x, parentRow.max.y),
        };
        CHECK(vertices_in(token(kit::colour_token::MUTED), rightOfPin, true) == 0);

        (void) editor.ok("play.stop");
        draw(editor, panel, scope);
        CHECK_FALSE(drawn_in(persist, row_of("Parent").bounds).has_value());
        CHECK_FALSE(drawn_in(play, row_of("Leaf").bounds).has_value());
    }

    TEST_CASE("regression - a selection that exists when the hierarchy first draws is scrolled into view") {
        // The phase 3 checkpoint: Cell (19), selected before the panel's first draw and below the fold, stayed out of
        // view. The reveal was spent in a frame whose tree did not show yet (the panel's first frames, while the dock
        // layout settles), so it never scrolled.
        editor_test::headless_editor editor = {};
        const core::json::document created = editor.ok("entity.create_many", core::json::object({{"count", 300}}));
        const std::string target = std::string(created.root()["guids"][250].as_string());
        select(editor, target);
        hierarchy_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 2000.0f));
        editor_test::ui_kit uiKit;
        // The panel's first frame in a window ImGui keeps hidden as it appears (no size given yet: it measures its
        // contents, which keep no height there), then frames in a window too short for the tree (as a dock node before
        // the layout gives it its size), then its size.
        const auto frame_at = [&](f32 height) {
            panel.update(editor.context());
            scope.begin_frame();
            {
                const editor_test::kit_frame kitFrame(editor.context());
                ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f), ImGuiCond_Always);
                if (height > 0.0f) {
                    ImGui::SetNextWindowSize(ImVec2(400.0f, height), ImGuiCond_Always);
                }
                panel.draw(editor.context());
            }
            scope.end_frame();
        };
        frame_at(0.0f);
        frame_at(40.0f);
        frame_at(40.0f);
        for (int frame = 0; frame < 3; ++frame) {
            frame_at(600.0f);
        }
        const ecs::entity entity = entity_of(editor, target);
        const std::optional<usize> row = panel.cache().find_row(entity);
        REQUIRE(row.has_value());
        const f32 top = static_cast<f32>(*row + 1) * 22.0f;
        CHECK(tree_window()->Scroll.y > 0.0f);
        CHECK(top >= tree_window()->Scroll.y);
        CHECK(top + 22.0f <= tree_window()->Scroll.y + tree_window()->Size.y);
        // Revealed once: the user's own scroll afterwards stays.
        ImGui::SetScrollY(tree_window(), 0.0f);
        for (int frame = 0; frame < 3; ++frame) {
            frame_at(600.0f);
        }
        CHECK(tree_window()->Scroll.y == 0.0f);
    }

    TEST_CASE("hierarchy_panel - the tool row, the tree and the footer run across the panel from edge to edge") {
        editor_test::headless_editor editor = {};
        (void) editor.create_entity("Thing");
        hierarchy_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        CHECK(body_inset() == doctest::Approx(0.0f));
    }

    TEST_CASE("hierarchy_panel - a steady frame allocates nothing and costs the same at any entity count") {
        // 04b 3.16.10: the hierarchy under 0.15 ms at any entity count. The frame's work follows the rows the view
        // shows: the same rows, record items and vertices at 300 and 6000 entities, and no allocation.
        std::array<usize, 2> drawn = {};
        std::array<usize, 2> items = {};
        std::array<usize, 2> vertices = {};
        std::array<u64, 2> lookups = {};
        const std::array<u32, 2> counts = {300, 6000};
        for (usize run = 0; run < counts.size(); ++run) {
            CAPTURE(counts[run]);
            editor_test::headless_editor editor = {};
            (void) editor.ok("entity.create_many", core::json::object({{"count", counts[run]}}));
            hierarchy_panel panel = {};
            imgui_frame_scope scope(math::vec2(1280.0f, 2000.0f));
            editor_test::ui_kit uiKit;
            frames(editor, panel, scope, 4);
            const u64 asked = editor.context().selection().lookups();
            CONJURE_CHECK_NO_ALLOCATIONS(draw(editor, panel, scope));
            lookups[run] = editor.context().selection().lookups() - asked;
            drawn[run] = panel.rows_drawn();
            items[run] = record().items().size();
            vertices[run] = static_cast<usize>(tree_window()->DrawList->VtxBuffer.Size);
        }
        CHECK(drawn[0] == drawn[1]);
        CHECK(items[0] == items[1]);
        CHECK(vertices[0] == vertices[1]);
        // No frame walks every row (3.16.12): the selection is asked about the rows drawn, never the scene's entities.
        CHECK(lookups[0] == lookups[1]);
        CHECK(lookups[0] > 0);
        CHECK(lookups[0] <= drawn[0]);
    }

    TEST_CASE("hierarchy_panel - zero canary vertices and zero stock items in every built-in theme at 100 and 150 % "
      "[kit_conformance]") {
        editor_test::headless_editor editor = {};
        const std::string root = editor.create_entity("Root");
        const std::string picked = editor.create_entity("Picked", root);
        const std::string asleep = editor.create_entity("Asleep");
        (void) editor.ok("entity.set_enabled", core::json::object({{"entity", asleep}, {"enabled", false}}));
        (void) editor.ok("play.start");
        (void) editor.ok("play.persist", core::json::object({{"entity", picked}, {"path", "transform.position"}}));
        select(editor, picked);
        hierarchy_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 2000.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        // A row under the pointer and the context menu open over it.
        right_click(editor, panel, scope, row_point("Asleep"));
        REQUIRE(record().find("create") != nullptr);
        kit_test::kit_probe_scope probe;
        for (const std::string_view name : kit_test::builtin_theme_names()) {
            editor.context().user_settings().activeTheme = std::string(name);
            editor.context().sync_themes();
            REQUIRE(editor.context().themes().active().name == name);
            for (const f32 scale : {1.0f, 1.5f}) {
                CAPTURE(name);
                CAPTURE(scale);
                uiKit.kit().apply_theme(editor.context().themes().active(), scale);
                draw(editor, panel, scope);
                probe.reset();
                draw(editor, panel, scope);
                CHECK(kit_test::canary_vertices() == 0);
                CHECK(probe.stock_items() == 0);
                CHECK(probe.stock_labels().empty());
                CHECK(probe.kit_items() > 0);
                CHECK(uiKit.kit().canary_warnings() == 0);
            }
        }
        (void) editor.ok("play.stop");
    }

    TEST_CASE("hierarchy_panel - the type icon: a prefab instance's, a camera's, a script's, a group's, or none") {
        editor_test::headless_editor editor = {};
        const std::string prefab = editor.create_entity("Prefab");
        (void) editor.create_entity("Inside", prefab);
        const std::string camera = editor.create_entity("Camera");
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
        const std::string scripted = editor.create_entity("Scripted");
#endif
        const std::string group = editor.create_entity("Group");
        (void) editor.create_entity("Member", group);
        const std::string plain = editor.create_entity("Plain");
        (void) editor.ok("prefab.create", core::json::object({{"entity", prefab}, {"path", "prefabs/thing"}}));
        (void) editor.ok("component.add", core::json::object({{"entity", camera}, {"type", "camera"}}));
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
        (void) editor.ok("script.attach", core::json::object({{"entity", scripted}, {"className", "Game.Unknown"}}));
#endif
        hierarchy_cache cache = {};
        selection_set selection = {};
        (void) cache.refresh_if_dirty(editor.scene(), selection);
        const auto icon_of = [&](const std::string &guid) {
            const std::optional<usize> row = cache.find_row(entity_of(editor, guid));
            REQUIRE(row.has_value());
            return hierarchy_panel::type_icon(editor.context(), cache.rows()[*row]);
        };
        // A prefab instance's icon wins over its children's group.
        CHECK(icon_of(prefab) == "entity.prefab");
        CHECK(icon_of(camera) == "entity.camera");
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
        CHECK(icon_of(scripted) == "entity.script");
#endif
        CHECK(icon_of(group) == "entity.group");
        CHECK(icon_of(plain).empty());
        // A camera with children is a camera.
        (void) editor.create_entity("Lens", camera);
        (void) cache.refresh_if_dirty(editor.scene(), selection);
        CHECK(icon_of(camera) == "entity.camera");
        // Drawn: the prefab's icon in its own prefab paint, the script's in the script colour; the plain row keeps the
        // icon's column, its name starting where its siblings' do.
        hierarchy_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 2000.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        CHECK(vertices_in(token(kit::colour_token::PREFAB), row_of("Prefab").bounds) > 0);
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
        CHECK(vertices_in(token(kit::colour_token::SCRIPT), row_of("Scripted").bounds) > 0);
#endif
        CHECK(vertices_in(token(kit::colour_token::SCRIPT), row_of("Plain").bounds) == 0);
    }

    TEST_CASE("hierarchy_panel - icon_components_of looks the icons' components up once, type_icon takes them") {
        editor_test::headless_editor editor = {};
        const std::string camera = editor.create_entity("Camera");
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
        const std::string scripted = editor.create_entity("Scripted");
#endif
        (void) editor.ok("component.add", core::json::object({{"entity", camera}, {"type", "camera"}}));
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
        (void) editor.ok("script.attach", core::json::object({{"entity", scripted}, {"className", "Game.Unknown"}}));
#endif
        hierarchy_cache cache = {};
        selection_set selection = {};
        (void) cache.refresh_if_dirty(editor.scene(), selection);
        const hierarchy_panel::icon_components ids = hierarchy_panel::icon_components_of(editor.context());
        CHECK(ids.camera == editor.context().components().find(core::string_id("conjure.renderer.camera")));
        CHECK(ids.script == editor.context().components().find(core::string_id("conjure.scripting.script_component")));
        REQUIRE(ids.camera.is_valid());
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
        REQUIRE(ids.script.is_valid());
#endif
        const auto row_of_entity = [&](const std::string &guid) -> const hierarchy_row & {
            const std::optional<usize> row = cache.find_row(entity_of(editor, guid));
            REQUIRE(row.has_value());
            return cache.rows()[*row];
        };
        CHECK(hierarchy_panel::type_icon(editor.context(), row_of_entity(camera), ids) == "entity.camera");
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
        CHECK(hierarchy_panel::type_icon(editor.context(), row_of_entity(scripted), ids) == "entity.script");
#endif
        // The ids given are the ones asked about: without them the type has no icon.
        const hierarchy_panel::icon_components none = {};
        CHECK(hierarchy_panel::type_icon(editor.context(), row_of_entity(camera), none).empty());
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
        CHECK(hierarchy_panel::type_icon(editor.context(), row_of_entity(scripted), none).empty());
#endif
        // Without a scene, no ids.
        editor.context().set_scene_state(false, "");
        const hierarchy_panel::icon_components closed = hierarchy_panel::icon_components_of(editor.context());
        CHECK_FALSE(closed.camera.is_valid());
        CHECK_FALSE(closed.script.is_valid());
    }
}
