#include "conjure/testing/doctest.h"

#include "conjure/testing/log_capture.h"

#include "editor_test_support.h"

#include "kit/support/kit_test_support.h"
#include "kit/text/bundled_font_support.h"
#include "ui/draw_test_support.h"
#include "ui/panel_test_support.h"

#include "editor/core/property_help.h"
#include "editor/kit/typography.h"
#include "editor/kit/widget_look.h"
#include "editor/ui/copy_name_menu.h"

#include "conjure/assets/asset_database.h"
#include "conjure/assets/asset_pack.h"
#include "conjure/core/json/document.h"
#include "conjure/core/math.h"
#include "conjure/core/vfs/native_file_system.h"
#include "conjure/editor/kit/containers.h"
#include "conjure/editor/kit/kit_context.h"
#include "conjure/editor/kit/popups.h"
#include "conjure/editor/kit/record.h"
#include "conjure/editor/kit/widget.h"
#include "conjure/editor/theme_library.h"
#include "conjure/editor/ui/imgui_frame_scope.h"
#include "conjure/editor/ui/panels/project_settings_panel.h"
#include "conjure/editor/undo_stack.h"
#include "conjure/engine/engine_config.h"
#include "conjure/engine/engine_context.h"
#include "conjure/engine/project.h"

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    #include "conjure/renderer/light.h"
    #include "conjure/renderer/render_settings.h"
    #include "conjure/renderer/renderer.h"

    #include "conjure/core/reflect/field_info.h"
    #include "conjure/core/reflect/type_info.h"
    #include "conjure/core/reflect/type_registry.h"
#endif

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <array>
#include <cfloat>
#include <filesystem>
#include <format>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// project_settings_panel.h (docs/design/04_editor.md 3.14; 04b 3.16.11 phase 4): project.json in a kit property grid,
// section by section, rows and sections in sentence words with what a setting does in the row's tooltip and the
// member's name in the file behind the row's menu, every edit one project.set_settings request (validated, saved,
// undoable), the refused edit's error under its row and the apply note, both wrapped, read-only members and lists as
// text, one wording for every empty section, nothing without a project, and the enforcement sweep. The rendering
// section's Defaults (render-settings design 5): a row per reflected field of the four settings groups, one leaf per
// edit (apply_render_default), Use engine default, the MSAA choice, FXAA subpixel only for FXAA, and the lenient-load
// problems under their rows or headers.

using namespace conjure;
using namespace conjure::editor;
using namespace conjure::editor::ui;

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
using editor_test::live_render_defaults;
using editor_test::rendering_on_disk;
#endif

namespace {
    /// <summary>
    /// update() and one kit frame of the panel in a window pinned at the origin, 700 x 4000, so every row shows.
    /// </summary>
    void draw_pinned(editor_test::headless_editor &editor, project_settings_panel &panel, imgui_frame_scope &scope) {
        panel.update(editor.context());
        scope.begin_frame();
        {
            const editor_test::kit_frame kitFrame(editor.context());
            ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f), ImGuiCond_Always);
            ImGui::SetNextWindowSize(ImVec2(700.0f, 4000.0f), ImGuiCond_Always);
            panel.draw(editor.context());
        }
        scope.end_frame();
    }

    void frames(editor_test::headless_editor &editor, project_settings_panel &panel, imgui_frame_scope &scope, int n) {
        for (int frame = 0; frame < n; ++frame) {
            draw_pinned(editor, panel, scope);
        }
    }

    /// <summary>
    /// 'count' frames of the panel in a window pinned at the origin, 'width' x 4000.
    /// </summary>
    void frames_at(
      editor_test::headless_editor &editor,
      project_settings_panel &panel,
      imgui_frame_scope &scope,
      f32 width,
      int count
    ) {
        for (int frame = 0; frame < count; ++frame) {
            panel.update(editor.context());
            scope.begin_frame();
            {
                const editor_test::kit_frame kitFrame(editor.context());
                ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f), ImGuiCond_Always);
                ImGui::SetNextWindowSize(ImVec2(width, 4000.0f), ImGuiCond_Always);
                panel.draw(editor.context());
            }
            scope.end_frame();
        }
    }

    [[nodiscard]] const kit::frame_record &record() {
        REQUIRE(kit::current() != nullptr);
        return kit::current()->record();
    }

    [[nodiscard]] bool is_field(kit::widget_kind kind) noexcept {
        return kind == kit::widget_kind::CHECKBOX || kind == kit::widget_kind::DROPDOWN ||
          kind == kit::widget_kind::TEXT_FIELD || kind == kit::widget_kind::NUMBER_FIELD ||
          kind == kit::widget_kind::VECTOR_FIELD || kind == kit::widget_kind::SEARCH_FIELD;
    }

    /// <summary>
    /// The record index of the property row keyed 'pointer' (field_pointer); REQUIREd to be drawn.
    /// </summary>
    [[nodiscard]] usize row_index(std::string_view pointer) {
        const std::span<const kit::record_item> items = record().items();
        for (usize index = 0; index < items.size(); ++index) {
            if (items[index].kind == kit::widget_kind::PROPERTY_ROW && record().key_of(items[index]) == pointer) {
                return index;
            }
        }
        FAIL("no row " << pointer);
        return 0;
    }

    /// <summary>
    /// The field a row holds (the first field recorded after it and before the next row or section), or with
    /// 'component' the vector field's component of that key ("x"); nullptr when the row holds none.
    /// </summary>
    [[nodiscard]] const kit::record_item *field_in(std::string_view pointer, std::string_view component = {}) {
        const std::span<const kit::record_item> items = record().items();
        for (usize index = row_index(pointer) + 1; index < items.size(); ++index) {
            const kit::record_item &item = items[index];
            if (item.kind == kit::widget_kind::PROPERTY_ROW || item.kind == kit::widget_kind::SECTION) {
                return nullptr;
            }
            if (!component.empty()) {
                const bool named = record().key_of(item) == "##" + std::string(component);
                if (item.kind == kit::widget_kind::NUMBER_FIELD && named) {
                    return &item;
                }
                continue;
            }
            if (is_field(item.kind)) {
                return &item;
            }
        }
        return nullptr;
    }

    /// <summary>
    /// The text ImGui's clipboard hooks hold in this test's context (capture_clipboard installs them).
    /// </summary>
    std::string sClipboard = {};

    void capture_clipboard() {
        sClipboard.clear();
        ImGuiPlatformIO &platform = ImGui::GetPlatformIO();
        platform.Platform_SetClipboardTextFn = [](ImGuiContext *, const char *text) {
            sClipboard = text != nullptr ? text : "";
        };
    }

    /// <summary>
    /// A right click at 'at': the pointer there for two frames, the right button down for one and up for one, then two
    /// frames for the menu it opens; the pointer leaves after.
    /// </summary>
    void right_click_at(
      editor_test::headless_editor &editor,
      project_settings_panel &panel,
      imgui_frame_scope &scope,
      const math::vec2 &at
    ) {
        ImGuiIO &io = ImGui::GetIO();
        io.AddMousePosEvent(at.x, at.y);
        frames(editor, panel, scope, 2);
        io.AddMouseButtonEvent(ImGuiMouseButton_Right, true);
        draw_pinned(editor, panel, scope);
        io.AddMouseButtonEvent(ImGuiMouseButton_Right, false);
        frames(editor, panel, scope, 3);
        io.AddMousePosEvent(-1000.0f, -1000.0f);
    }

    /// <summary>
    /// The clipboard after "Copy name in project.json" in the menu a right click at 'at' opens; "" without that menu.
    /// </summary>
    [[nodiscard]] std::string copied_name_at(
      editor_test::headless_editor &editor,
      project_settings_panel &panel,
      imgui_frame_scope &scope,
      const math::vec2 &at
    ) {
        sClipboard.clear();
        right_click_at(editor, panel, scope, at);
        const kit::record_item *item = record().find(COPY_SETTING_NAME_ITEM);
        if (item != nullptr) {
            ImGui::ActivateItemByID(item->id);
        }
        frames(editor, panel, scope, 2);
        return sClipboard;
    }

    /// <summary>
    /// A point on the label of the row keyed 'pointer'.
    /// </summary>
    [[nodiscard]] math::vec2 on_label(std::string_view pointer) {
        const kit::rect row = record().items()[row_index(pointer)].bounds;
        return math::vec2(row.min.x + 30.0f, row.min.y + 8.0f);
    }

    [[nodiscard]] u32 field_id(std::string_view section, std::string_view key) {
        const kit::record_item *field = field_in(project_settings_panel::field_pointer(section, key));
        REQUIRE_MESSAGE(field != nullptr, project_settings_panel::field_pointer(section, key));
        return field->id;
    }

    [[nodiscard]] bool label_holds(std::string_view text) {
        for (const kit::record_item &item : record().items()) {
            if (item.kind == kit::widget_kind::LABEL && record().text_of(item).find(text) != std::string_view::npos) {
                return true;
            }
        }
        return false;
    }

    /// <summary>
    /// A section note such as Collides With has the same ink as help. Only take the caption at the start
    /// of the actual tooltip window, whether a single line or the kit's recorded wrapped paragraph.
    /// </summary>
    [[nodiscard]] std::string tooltip_text() {
        for (const ImGuiWindow *window : ImGui::GetCurrentContext()->Windows) {
            if (!window->Active || (window->Flags & ImGuiWindowFlags_Tooltip) == 0) {
                continue;
            }
            const ImVec2 start = window->DC.CursorStartPos;
            for (const kit::record_item &item : record().items()) {
                if (item.kind == kit::widget_kind::LABEL && item.role == kit::type_role::CAPTION &&
                    item.text == kit::colour_token::BODY_TEXT && item.bounds.min.x == start.x &&
                    item.bounds.min.y == start.y) {
                    return std::string(record().text_of(item));
                }
            }
        }
        return {};
    }

    /// <summary>
    /// True when the last frame drew the property row keyed 'pointer'.
    /// </summary>
    [[nodiscard]] bool has_row(std::string_view pointer) {
        for (const kit::record_item &item : record().items()) {
            if (item.kind == kit::widget_kind::PROPERTY_ROW && record().key_of(item) == pointer) {
                return true;
            }
        }
        return false;
    }

    /// <summary>
    /// The text of the first label a row holds (a read-only value), "" when it holds none.
    /// </summary>
    [[nodiscard]] std::string value_text_of(std::string_view pointer) {
        const std::span<const kit::record_item> items = record().items();
        for (usize index = row_index(pointer) + 1; index < items.size(); ++index) {
            const kit::record_item &item = items[index];
            if (item.kind == kit::widget_kind::PROPERTY_ROW || item.kind == kit::widget_kind::SECTION) {
                break;
            }
            if (item.kind == kit::widget_kind::LABEL) {
                return std::string(record().text_of(item));
            }
        }
        return {};
    }

    /// <summary>
    /// The CAPTION labels in 'colour' recorded after the record item at 'from' and before the next row, section or
    /// label of another look: a wrapped note's lines, in their order.
    /// </summary>
    [[nodiscard]] std::vector<kit::record_item> note_lines(usize from, kit::colour_token colour) {
        std::vector<kit::record_item> lines = {};
        const std::span<const kit::record_item> items = record().items();
        for (usize index = from + 1; index < items.size(); ++index) {
            const kit::record_item &item = items[index];
            if (item.kind == kit::widget_kind::PROPERTY_ROW || item.kind == kit::widget_kind::SECTION) {
                break;
            }
            if (item.kind != kit::widget_kind::LABEL) {
                continue;
            }
            if (item.role != kit::type_role::CAPTION || item.text != colour) {
                if (!lines.empty()) {
                    break;
                }
                continue;
            }
            lines.push_back(item);
        }
        return lines;
    }

    /// <summary>
    /// The lines' texts joined by single spaces, as the note reads whole.
    /// </summary>
    [[nodiscard]] std::string joined(const std::vector<kit::record_item> &lines) {
        std::string text = {};
        for (const kit::record_item &line : lines) {
            if (!text.empty()) {
                text += ' ';
            }
            text += record().text_of(line);
        }
        return text;
    }

    /// <summary>
    /// The record index of the section keyed 'key'; REQUIREd to be drawn.
    /// </summary>
    [[nodiscard]] usize section_index(std::string_view key) {
        const std::span<const kit::record_item> items = record().items();
        for (usize index = 0; index < items.size(); ++index) {
            if (items[index].kind == kit::widget_kind::SECTION && record().key_of(items[index]) == key) {
                return index;
            }
        }
        FAIL("no section " << key);
        return 0;
    }

    /// <summary>
    /// Types 'text' into a text or number field as the keyboard does (Enter starts its text edit with the whole text
    /// selected), replaces what it held and presses Enter.
    /// </summary>
    void type_into(
      editor_test::headless_editor &editor,
      project_settings_panel &panel,
      imgui_frame_scope &scope,
      u32 field,
      const char *text
    ) {
        ImGuiIO &io = ImGui::GetIO();
        ImGui::ActivateItemByID(field);
        ImGui::GetCurrentContext()->NavNextActivateFlags = ImGuiActivateFlags_PreferInput;
        frames(editor, panel, scope, 2);
        REQUIRE(ImGui::GetActiveID() == field);
        io.AddKeyEvent(ImGuiMod_Ctrl, true);
        io.AddKeyEvent(ImGuiKey_A, true);
        draw_pinned(editor, panel, scope);
        io.AddKeyEvent(ImGuiKey_A, false);
        io.AddKeyEvent(ImGuiMod_Ctrl, false);
        io.AddInputCharactersUTF8(text);
        draw_pinned(editor, panel, scope);
        io.AddKeyEvent(ImGuiKey_Enter, true);
        draw_pinned(editor, panel, scope);
        io.AddKeyEvent(ImGuiKey_Enter, false);
        frames(editor, panel, scope, 2);
    }

    [[nodiscard]] const engine::project_description &description(editor_test::headless_editor &editor) {
        REQUIRE(editor.context().project() != nullptr);
        return editor.context().project()->description();
    }

    /// <summary>
    /// The rendering Defaults rows the last frame drew.
    /// </summary>
    [[nodiscard]] usize default_rows_drawn() {
        usize rows = 0;
        for (const kit::record_item &item : record().items()) {
            const bool row = item.kind == kit::widget_kind::PROPERTY_ROW;
            if (row && record().key_of(item).starts_with("/rendering/defaults/")) {
                ++rows;
            }
        }
        return rows;
    }

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    /// <summary>
    /// The record index of the property group keyed 'key' (the rendering Defaults' "defaults" or a group's "ssao");
    /// REQUIREd to be drawn.
    /// </summary>
    [[nodiscard]] usize group_index(std::string_view key) {
        const std::span<const kit::record_item> items = record().items();
        for (usize index = 0; index < items.size(); ++index) {
            if (items[index].kind == kit::widget_kind::PROPERTY_GROUP && record().key_of(items[index]) == key) {
                return index;
            }
        }
        FAIL("no group " << key);
        return 0;
    }

    /// <summary>
    /// The key of a rendering Defaults row: "/rendering/defaults/<group>/<key>" (the key as project.json spells it).
    /// </summary>
    [[nodiscard]] std::string default_row(std::string_view group, std::string_view key) {
        return project_settings_panel::field_pointer(std::string("rendering/defaults/") + std::string(group), key);
    }

    /// <summary>
    /// The list rows the last frame drew (an open choice's options), as recorded, in their order.
    /// </summary>
    [[nodiscard]] std::vector<kit::record_item> list_row_items() {
        std::vector<kit::record_item> rows = {};
        for (const kit::record_item &item : record().items()) {
            if (item.kind == kit::widget_kind::LIST_ROW) {
                rows.push_back(item);
            }
        }
        return rows;
    }

    /// <summary>
    /// The texts of the list rows the last frame drew (an open choice's options), in their order.
    /// </summary>
    [[nodiscard]] std::vector<std::string> list_rows() {
        std::vector<std::string> rows = {};
        for (const kit::record_item &item : list_row_items()) {
            rows.emplace_back(record().text_of(item));
        }
        return rows;
    }

    /// <summary>
    /// Opens the choice of the row keyed 'pointer' and picks its option 'option': the choice sends at once.
    /// </summary>
    void choose(
      editor_test::headless_editor &editor,
      project_settings_panel &panel,
      imgui_frame_scope &scope,
      std::string_view pointer,
      std::string_view option
    ) {
        const kit::record_item *choice = field_in(pointer);
        REQUIRE_MESSAGE(choice != nullptr, pointer);
        REQUIRE(choice->kind == kit::widget_kind::DROPDOWN);
        ImGui::ActivateItemByID(choice->id);
        frames(editor, panel, scope, 2);
        const kit::record_item *row = nullptr;
        for (const kit::record_item &item : record().items()) {
            if (item.kind == kit::widget_kind::LIST_ROW && record().text_of(item) == option) {
                row = &item;
            }
        }
        REQUIRE_MESSAGE(row != nullptr, option);
        ImGui::ActivateItemByID(row->id);
        frames(editor, panel, scope, 2);
    }

    /// <summary>
    /// Closes every open popup (an open choice's list) without picking, as a click elsewhere does but without the
    /// pointer, then two frames settle it. Escape would close nothing here: ImGui's keyboard navigation is off.
    /// </summary>
    void close_popups(editor_test::headless_editor &editor, project_settings_panel &panel, imgui_frame_scope &scope) {
        if (ImGui::GetCurrentContext()->OpenPopupStack.Size > 0) {
            ImGui::ClosePopupToLevel(0, false);
        }
        frames(editor, panel, scope, 2);
        REQUIRE(ImGui::GetCurrentContext()->OpenPopupStack.Size == 0);
    }

    /// <summary>
    /// A left click at 'at': the pointer there for a frame, the button down for one and up for one, then two frames
    /// settle what it did; the pointer leaves after.
    /// </summary>
    void click_at(
      editor_test::headless_editor &editor,
      project_settings_panel &panel,
      imgui_frame_scope &scope,
      const math::vec2 &at
    ) {
        scope.set_mouse(at, false);
        draw_pinned(editor, panel, scope);
        scope.set_mouse(at, true);
        draw_pinned(editor, panel, scope);
        scope.set_mouse(at, false);
        frames(editor, panel, scope, 2);
        scope.set_mouse(math::vec2(-1000.0f, -1000.0f), false);
    }

    /// <summary>
    /// Rests the pointer on the value of the row keyed 'pointer' (its tooltip shows over the value as over the label)
    /// for 40 frames, so its tooltip shows; the pointer stays.
    /// </summary>
    void hover_row(
      editor_test::headless_editor &editor,
      project_settings_panel &panel,
      imgui_frame_scope &scope,
      std::string_view pointer
    ) {
        const kit::record_item *field = field_in(pointer);
        REQUIRE_MESSAGE(field != nullptr, pointer);
        scope.set_mouse(field->bounds.centre(), false);
        frames(editor, panel, scope, 40);
    }

    /// <summary>
    /// What a settings group's field does, as its rows say it; REQUIREd to have a text.
    /// </summary>
    template <typename Settings>
    [[nodiscard]] std::string field_help(std::string_view name) {
        const core::reflect::type_info *type = core::reflect::type_info_of<Settings>();
        REQUIRE(type != nullptr);
        const core::reflect::field_info *field = type->find_field(name);
        REQUIRE(field != nullptr);
        const std::string text(help::field_text(*type, *field));
        REQUIRE_FALSE(text.empty());
        return text;
    }

    /// <summary>
    /// A right click over the value of the row keyed 'pointer': the pointer there for a frame, the right button down
    /// for one and up for one, then a frame for the menu it opens; the pointer leaves after.
    /// </summary>
    void right_click_value(
      editor_test::headless_editor &editor,
      project_settings_panel &panel,
      imgui_frame_scope &scope,
      std::string_view pointer
    ) {
        const kit::record_item *field = field_in(pointer);
        REQUIRE_MESSAGE(field != nullptr, pointer);
        const math::vec2 at = field->bounds.centre();
        ImGuiIO &io = ImGui::GetIO();
        io.AddMousePosEvent(at.x, at.y);
        draw_pinned(editor, panel, scope);
        io.AddMouseButtonEvent(ImGuiMouseButton_Right, true);
        draw_pinned(editor, panel, scope);
        io.AddMouseButtonEvent(ImGuiMouseButton_Right, false);
        frames(editor, panel, scope, 2);
        io.AddMousePosEvent(-1000.0f, -1000.0f);
    }
#endif

    // The three Add buttons share a key. Look within the requested section, or in just one numbered row
    // for Remove and Restore. Use the rendered hit area, including at the narrow dock width.
    struct layers_view {
        editor_test::headless_editor editor;
        project_settings_panel panel = {};
        imgui_frame_scope scope{math::vec2(1280.0f, 4000.0f)};
        editor_test::ui_kit uiKit;
        f32 width = 700.0f;

        explicit layers_view(const editor_test::headless_editor_options &options = {}) :
            editor(options) {
            draw();
        }

        void draw(int count = 3) {
            frames_at(editor, panel, scope, width, count);
        }

        void click(const kit::record_item &item) {
            REQUIRE(item.has(kit::item_state_flags::VISIBLE));
            const auto at = item.bounds.centre();
            scope.set_mouse(at, false);
            draw(2);
            scope.set_mouse(at, true);
            draw(1);
            scope.set_mouse(at, false);
            draw(1);
            scope.set_mouse(math::vec2(-1000.0f, -1000.0f), false);
            draw();
        }

        void press(usize from, std::string_view label) {
            CAPTURE(label);
            const auto items = record().items();
            const bool oneRow = items[from].kind == kit::widget_kind::PROPERTY_ROW;
            for (const auto &item : items.subspan(from + 1)) {
                if (item.kind == kit::widget_kind::SECTION || (oneRow && item.kind == kit::widget_kind::PROPERTY_ROW)) {
                    break;
                }
                if (item.kind == kit::widget_kind::BUTTON && record().text_of(item) == label) {
                    click(item);
                    return;
                }
            }
            FAIL("No list button " << label);
        }

        void change(std::string_view action) {
            press(section_index("list_changes"), action);
        }

        void rename(std::string_view row, const char *name) {
            const auto &field = CONJURE_REQUIRE_NOT_NULL(field_in(row));
            REQUIRE(field.kind == kit::widget_kind::TEXT_FIELD);
            type_into(editor, panel, scope, field.id, name);
        }

        [[nodiscard]] std::string question() {
            return panel.list_question(editor.context());
        }

        [[nodiscard]] std::string bytes() {
            return editor_test::read_text_file(editor.context().project()->file_path());
        }
    };

    [[nodiscard]] const kit::record_item &pair_box(std::string_view key) {
        CAPTURE(key);
        const auto &cell = CONJURE_REQUIRE_NOT_NULL(record().find(key));
        REQUIRE(cell.kind == kit::widget_kind::CHECKBOX);
        REQUIRE(cell.has(kit::item_state_flags::VISIBLE));
        return cell;
    }

    [[nodiscard]] bool pair_checked(std::string_view key) {
        return pair_box(key).text == kit::colour_token::ACCENT_FILL_TEXT;
    }
}

TEST_SUITE("editor/ui/panels/project_settings_panel") {

    TEST_CASE("project_settings_panel - constructs titled Project settings") {
        project_settings_panel panel = {};
        CHECK(panel.title() == "Project settings");
        CHECK(panel.is_open());
        CHECK(panel.edits_sent() == 0);
        CHECK(panel.fields_drawn() == 0);
        CHECK(panel.last_error().empty());
        panel.set_registry_name("project_settings");
        CHECK(panel.window_name() == "Project settings###project_settings");
        CHECK(project_settings_panel::field_pointer("window", "width") == "/window/width");
        CHECK(project_settings_panel::field_pointer("", "startup_scene") == "/startup_scene");
    }

    TEST_CASE("project_settings_panel - without a project it shows only that none is open") {
        editor_test::headless_editor_options options = {};
        options.withProject = false;
        options.withScene = false;
        editor_test::headless_editor editor(options);
        project_settings_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        CHECK(panel.fields_drawn() == 0);
        CHECK(record().find(project_settings_panel::NO_PROJECT_KEY) != nullptr);
        CHECK(record().find(project_settings_panel::GRID_KEY) == nullptr);
        const core::json::document width = core::json::init_value(800).to_document();
        CHECK_FALSE(panel.apply_setting(editor.context(), "window", "width", width));
        CHECK(panel.edits_sent() == 0);
        CHECK_FALSE(panel.last_error().empty());
    }

    TEST_CASE("project_settings_panel - draws every member of project.json, a section per settings object") {
        editor_test::headless_editor editor = {};
        project_settings_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 4000.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        // The folder, then one row per member of every section of the file (and one per layer name).
        usize expected = 1;
        usize sections = 1;
        const core::json::document file = editor.context().project()->to_json();
        for (const auto [key, item] : file.root().members()) {
            // The three editable lists have dedicated sections. Their fields are counted separately below.
            if (key == "layers") {
                sections += 3;
                continue;
            }
            expected += item.is_object() ? item.size() : (item.is_array() ? item.size() : 1);
            if ((key == "audio" && item.contains("groups")) ||
                (key == "extensions" && item.contains("physics_layers"))) {
                --expected;
            }
            sections += item.is_object() || item.is_array() ? 1u : 0u;
            if (key == "window" && !item.contains("title")) {
                ++expected;     // An inherited title still has a field.
            }
            if (key == "ui") {
                // The Text header replaces the single object row. Each member has its own field.
                expected += item["text"].size() - 1;
            }
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
            // The rendering defaults are no member row: their Defaults group draws a row per reflected field (26
            // with the engine's defaults, the FXAA subpixel hidden while the post filter is none).
            if (key == "rendering") {
                expected -= item.contains(project_settings_panel::DEFAULTS_KEY) ? 1u : 0u;
                expected += 26;
            }
#else
            (void) key;
#endif
        }
        CHECK(panel.fields_drawn() == expected);
        CHECK(record().count(kit::widget_kind::SECTION) == sections);
        CHECK(panel.edits_sent() == 0);
        // The Project section first, then one titled after each object's key ("window": "Window").
        const kit::record_item *project = record().find(project_settings_panel::PROJECT_SECTION_KEY);
        REQUIRE(project != nullptr);
        CHECK(record().text_of(*project) == "Project");
        const kit::record_item *window = record().find("window");
        REQUIRE(window != nullptr);
        CHECK(window->kind == kit::widget_kind::SECTION);
        CHECK(record().text_of(*window) == "Window");
        // Each row is labelled with its key in sentence words; the folder is the project's.
        CHECK(record().text_of(record().items()[row_index("/window/width")]) == "Width");
        CHECK(label_holds(editor.project_directory().filename().generic_string()));
        const auto note = joined(note_lines(section_index(project_settings_panel::PROJECT_SECTION_KEY),
          kit::colour_token::FAINT));
        CHECK(note.starts_with("Apply saves layer and sound group lists together. Other edits save to project.cnjr "
          "at once."));
        CHECK(record().text_of(record().items()[section_index("layers")]) == "Object Layers");
        CHECK(record().text_of(record().items()[section_index("collision_layers")]) == "Collision Layers");
        CHECK(record().text_of(record().items()[section_index("sound_groups")]) == "Sound Groups");
        CHECK(has_row("/layers/#none"));
        CHECK(field_in("collision_0") != nullptr);
        CHECK_FALSE(has_row("/audio/groups"));
        CHECK_FALSE(has_row("/extensions/physics_layers"));
    }

    TEST_CASE("project_settings_panel - rows and sections read in sentence words, the row's tooltip says what the "
      "setting does") {
        // The v10 images: labels were the file's raw keys, cut at the 78 px label slot ("max_fixed_ste...").
        editor_test::headless_editor editor = {};
        project_settings_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 4000.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        const auto label_of = [](std::string_view pointer) {
            return std::string(record().text_of(record().items()[row_index(pointer)]));
        };
        CHECK(label_of("/schema_version") == "Schema version");
        CHECK(label_of("/engine_version") == "Engine version");
        CHECK(label_of("/startup_scene") == "Startup scene");
        CHECK(label_of("/folder") == "Folder");
        CHECK(label_of("/time/max_fixed_steps_per_frame") == "Max fixed steps per frame");
        CHECK(label_of("/audio/speed_of_sound") == "Speed of sound");
        CHECK(label_of("/audio/doppler_factor") == "Doppler factor");
        CHECK(label_of("/modules/engine_plugins") == "Engine plugins");
        CHECK(label_of("/rendering/gpu_validation") == "GPU validation");
        CHECK(label_of("/scripting/debug_symbols") == "Debug symbols");
        // No label is a key: none holds an underscore.
        for (const kit::record_item &item : record().items()) {
            if (item.kind == kit::widget_kind::PROPERTY_ROW) {
                CHECK(record().text_of(item).find('_') == std::string_view::npos);
            }
        }
        CHECK(record().text_of(record().items()[section_index("window")]) == "Window");
        CHECK(record().text_of(record().items()[section_index("rendering")]) == "Rendering");
        // A check box's accessible name is its label too.
        const kit::record_item *vsync = field_in("/window/vsync");
        REQUIRE(vsync != nullptr);
        CHECK(record().text_of(*vsync).find("Vsync") != std::string_view::npos);
        // Resting on a row says what the setting does, never its name in the file: a number, a flag, a choice, a path
        // and a value the panel only reads.
        const auto hover_at = [&](const kit::rect &row, f32 across) {
            scope.set_mouse(math::vec2(row.min.x + across, row.centre().y), false);
            frames(editor, panel, scope, 40);
        };
        const auto hover = [&](std::string_view pointer) {
            hover_at(record().items()[row_index(pointer)].bounds, 30.0f);
        };
        constexpr std::array<std::pair<std::string_view, std::string_view>, 7> SETTINGS = {{
            {"window", "width"},
            {"window", "vsync"},
            {"rendering", "backend"},
            {"time", "max_fixed_steps_per_frame"},
            {"", "startup_scene"},
            {"", "schema_version"},
            {"", "folder"},
        }};
        for (const auto &[section, key] : SETTINGS) {
            const std::string pointer = project_settings_panel::field_pointer(section, key);
            CAPTURE(pointer);
            const std::string_view text = help::setting_text(section, key);
            REQUIRE_FALSE(text.empty());
            hover(pointer);
            CHECK(tooltip_text() == text);
        }
        // The include list is a group: its title says it, and so does its row for one more asset, whose label moves in
        // under the title. The row spans the panel from its left edge, so the pointer goes further across.
        const std::string_view includes = help::setting_text("assets", "always_include");
        REQUIRE_FALSE(includes.empty());
        const kit::record_item *group = record().find("always_include");
        REQUIRE(group != nullptr);
        REQUIRE(group->kind == kit::widget_kind::PROPERTY_GROUP);
        hover_at(group->bounds, 60.0f);
        CHECK(tooltip_text() == includes);
        hover("/physics/gravity");
        CHECK(tooltip_text() != includes);
        hover_at(record().items()[row_index("/assets/always_include")].bounds, 60.0f);
        CHECK(tooltip_text() == includes);
        // The object list is now editable in the panel.
        hover("/physics/gravity");
        CHECK(tooltip_text() == help::setting_text("physics", "gravity"));
        hover(project_settings_panel::field_pointer("layers", "#none"));
        CHECK(tooltip_text() == "Choose Add to name an object layer.");
        // In a narrow panel the slot cuts the label: it shows whole in place under the pointer (#399), and the tooltip
        // still holds the help alone.
        frames_at(editor, panel, scope, 300.0f, 2);
        CHECK(label_of("/time/max_fixed_steps_per_frame") == "Max fixed steps per frame");
        const kit::rect cutRow = record().items()[row_index("/time/max_fixed_steps_per_frame")].bounds;
        CHECK(cutRow.height() == uiKit.kit().tokens().px(kit::metric::ROW));
        scope.set_mouse(math::vec2(cutRow.min.x + 30.0f, cutRow.min.y + 4.0f), false);
        frames_at(editor, panel, scope, 300.0f, 40);
        const kit::record_item *revealed = record().find(kit::detail::LABEL_REVEAL_KEY);
        REQUIRE(revealed != nullptr);
        CHECK(record().text_of(*revealed) == "Max fixed steps per frame");
        CHECK(tooltip_text() == help::setting_text("time", "max_fixed_steps_per_frame"));
    }

    TEST_CASE("project_settings_panel - list Undo takes one draft change and Revert takes the rest") {
        layers_view view;
        const auto original = view.bytes();
        const auto before = view.editor.context().undo().cursor();
        view.press(section_index("layers"), "Add");
        CHECK(view.question() == "Apply changes to Object Layers?");
        view.rename("/layers/0", "Pickup");
        view.press(section_index("sound_groups"), "Add");
        CHECK(view.question() == "Apply changes to Object Layers and Sound Groups?");
        CHECK(label_holds("Unsaved List Changes"));
        REQUIRE(has_row("audio.groups[0]"));
        CHECK(description(view.editor).layers.empty());
        CHECK(description(view.editor).audio.groups.empty());
        CHECK(view.bytes() == original);

        view.change("Undo");
        CHECK_FALSE(has_row("audio.groups[0]"));
        CHECK(view.question() == "Apply changes to Object Layers?");
        CHECK(record().text_of(CONJURE_REQUIRE_NOT_NULL(field_in("/layers/0"))) == "Pickup");
        view.change("Revert");
        CHECK(view.question().empty());
        CHECK(has_row("/layers/#none"));
        CHECK_FALSE(has_row("/layers/0"));
        CHECK(record().find("list_changes") == nullptr);
        CHECK(view.editor.context().undo().cursor() == before);
        CHECK(view.bytes() == original);
    }

    TEST_CASE("project_settings_panel - Apply saves three lists and a collision pair as one undoable edit") {
        layers_view view;
        const auto before = view.editor.context().undo().cursor();
        const auto original = view.bytes();
        view.press(section_index("layers"), "Add");
        view.rename("/layers/0", "Collectible");
        view.press(section_index("collision_layers"), "Add");
        view.rename("collision_1", "Player");
        view.press(section_index("collision_layers"), "Add");
        view.rename("collision_2", "Bullet");
        view.click(pair_box("2_1"));
        CHECK_FALSE(pair_checked("1_2"));
        CHECK_FALSE(pair_checked("2_1"));
        CHECK(pair_checked("1_1"));
        view.press(section_index("sound_groups"), "Add");
        view.rename("audio.groups[0]", "Hits");
        CHECK(view.question() ==
          "Apply changes to Object Layers, Collision Layers and Collides With, and Sound Groups?");
        CHECK(view.bytes() == original);
        view.change("Apply");
        CHECK(view.question().empty());
        CHECK(view.editor.context().undo().cursor() == before + 1);
        const auto saved = view.bytes();
        CHECK(saved != original);
        const auto check_lists = [&] {
            const auto &project = description(view.editor);
            REQUIRE(project.layers.size() == 1);
            CHECK(project.layers.front() == "Collectible");
            REQUIRE(project.audio.groups.size() == 1);
            CHECK(project.audio.groups.front().name == "Hits");
            const auto physics = project.extensions.root()["physics_layers"];
            REQUIRE(physics["names"].size() == 3);
            CHECK(physics["names"][1].as_string() == "Player");
            CHECK(physics["names"][2].as_string() == "Bullet");
            REQUIRE(physics["ignore"].size() == 1);
            CHECK(physics["ignore"][0][0].as_string() == "Player");
            CHECK(physics["ignore"][0][1].as_string() == "Bullet");
        };
        check_lists();
        (void) view.editor.ok("history.undo");
        view.draw();
        CHECK(view.bytes() == original);
        CHECK(has_row("/layers/#none"));
        CHECK_FALSE(has_row("collision_1"));
        CHECK_FALSE(has_row("audio.groups[0]"));
        (void) view.editor.ok("history.redo");
        view.draw();
        CHECK(view.bytes() == saved);
        check_lists();
        CHECK_FALSE(pair_checked("1_2"));
        CHECK_FALSE(pair_checked("2_1"));
    }

    TEST_CASE("project_settings_panel - paging and hovering keep both collision names and the symmetric check") {
        editor_test::headless_editor_options options = {};
        options.extraProjectJson = R"("extensions":{"physics_layers":{
            "names":["default","Player","Water","Stone","Glass","Enemy","Terrain","Spark","Bullet","Door","Pad","UI"],
            "ignore":[["Player","Bullet"]]
        }})";
        layers_view view(options);
        view.width = 260.0f;
        view.draw();
        REQUIRE(label_holds("1 of 3"));
        CHECK(record().find("1_4") == nullptr);
        CHECK(record().text_of(pair_box("8_1")) == "Bullet × Player");
        CHECK_FALSE(pair_checked("8_1"));
        view.scope.set_mouse(pair_box("8_1").bounds.centre(), false);
        view.draw(40);
        CHECK(tooltip_text() == "Bullet × Player");
        view.click(pair_box("8_1"));
        CHECK(pair_checked("8_1"));
        view.press(section_index("collision_layers"), "Next");
        CHECK(label_holds("2 of 3"));
        CHECK(record().find("8_1") == nullptr);
        CHECK(record().text_of(pair_box("1_4")) == "Player × Glass");
        view.press(section_index("collision_layers"), "Next");
        CHECK(label_holds("3 of 3"));
        CHECK(pair_checked("1_8"));
        CHECK(record().text_of(pair_box("1_8")) == "Player × Bullet");
        view.scope.set_mouse(pair_box("1_8").bounds.centre(), false);
        view.draw(40);
        CHECK(tooltip_text() == "Player × Bullet");
        view.press(section_index("collision_layers"), "Next");
        CHECK(label_holds("1 of 3"));
        view.press(section_index("collision_layers"), "Previous");
        CHECK(label_holds("3 of 3"));

        view.width = 560.0f;
        view.draw();
        CHECK_FALSE(label_holds("of 3"));
        for (usize column = 0; column < 12; ++column) {
            CAPTURE(column);
            CHECK(pair_checked(std::format("1_{}", column)));
        }
        view.change("Undo");
        CHECK_FALSE(pair_checked("1_8"));
        CHECK_FALSE(pair_checked("8_1"));
        CHECK(view.question().empty());
    }

    TEST_CASE("project_settings_panel - Restore reuses the retired collision number and its previous pairs") {
        editor_test::headless_editor_options options = {};
        options.extraProjectJson = R"("extensions":{"physics_layers":{
            "names":["default","Player","Bullet","Water"],"ignore":[["Player","Bullet"]]
        }})";
        layers_view view(options);
        const auto original = view.bytes();
        view.width = 260.0f;
        view.draw();
        CHECK_FALSE(label_holds("1 of 2"));
        CHECK_FALSE(pair_checked("1_2"));
        CHECK(pair_checked("2_3"));
        view.press(row_index("collision_1"), "Remove");
        CHECK(value_text_of("collision_1") == "Missing · Player (1)");
        CHECK(record().find("1_2") == nullptr);
        CHECK(record().find("2_1") == nullptr);
        CHECK(pair_checked("2_3"));
        view.press(section_index("collision_layers"), "Add");
        CHECK(has_row("collision_4"));
        CHECK(record().text_of(pair_box("2_4")) == "Bullet × Layer 4");
        view.change("Apply");
        CHECK(label_holds("Scripts may still use Player."));
        view.change("Cancel");
        CHECK(view.bytes() == original);
        view.change("Apply");
        view.change("Apply Changes");
        REQUIRE(view.question().empty());
        const auto retired = description(view.editor).extensions.root()["physics_layers"]["retired"];
        REQUIRE(retired.size() == 1);
        CHECK(retired[0].as_u64() == 1);
        CHECK(record().find("2_1") == nullptr);
        view.press(row_index("collision_1"), "Restore");
        CHECK(label_holds("1 of 2"));
        CHECK_FALSE(pair_checked("1_2"));
        CHECK_FALSE(pair_checked("2_1"));
        CHECK(record().text_of(pair_box("2_1")) == "Bullet × Player");
        view.change("Apply");
        const auto restored = description(view.editor).extensions.root()["physics_layers"];
        CHECK(restored["retired"].size() == 0);
        CHECK(restored["names"][1].as_string() == "Player");
        CHECK(restored["names"][4].as_string() == "Layer 4");
        CHECK_FALSE(pair_checked("2_1"));
    }

    TEST_CASE("project_settings_panel - a conflicting client edit refuses Apply and Revert shows the client list") {
        layers_view view;
        view.press(section_index("layers"), "Add");
        view.rename("/layers/0", "Draft");
        (void) view.editor.ok("project.set_settings", core::json::object({
            {"settings", core::json::object({{"layers", core::json::array({"Client"})}})}
        }));
        const auto saved = view.bytes();
        const auto cursor = view.editor.context().undo().cursor();
        view.draw();
        view.change("Apply");
        CHECK(label_holds("layers changed while you edited it."));
        CHECK(view.bytes() == saved);
        CHECK(view.editor.context().undo().cursor() == cursor);
        CHECK(record().text_of(CONJURE_REQUIRE_NOT_NULL(field_in("/layers/0"))) == "Draft");
        view.change("Revert");
        CHECK(view.question().empty());
        CHECK(record().text_of(CONJURE_REQUIRE_NOT_NULL(field_in("/layers/0"))) == "Client");
    }

    TEST_CASE("project_settings_panel - Play and Pause keep a waiting draft separate from the running lists") {
        layers_view view;
        const auto saved = view.bytes();
        view.press(section_index("layers"), "Add");
        view.rename("/layers/0", "Draft");
        (void) view.editor.ok("play.start");
        for (const auto action : {"playing", "paused"}) {
            CAPTURE(action);
            if (std::string_view(action) == "paused") {
                (void) view.editor.ok("play.pause");
            }
            view.draw();
            CHECK(label_holds("Your list changes are waiting until you stop the game."));
            CHECK(has_row("/layers/#none"));
            CHECK_FALSE(has_row("/layers/0"));
            CHECK(pair_box("0_0").has(kit::item_state_flags::DISABLED));
            CHECK(view.question() == "Apply changes to Object Layers?");
            CHECK(view.bytes() == saved);
        }
        (void) view.editor.ok("play.stop");
        view.draw();
        CHECK(record().text_of(CONJURE_REQUIRE_NOT_NULL(field_in("/layers/0"))) == "Draft");
        CHECK_FALSE(pair_box("0_0").has(kit::item_state_flags::DISABLED));
        view.change("Revert");
        CHECK(view.bytes() == saved);
    }

    TEST_CASE("project_settings_panel - a right click on a row copies the setting's name in project.json") {
        editor_test::headless_editor_options options = {};
        options.extraProjectJson = R"("layers": ["Default", "Water"])";
        editor_test::headless_editor editor(options);
        project_settings_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 4000.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        capture_clipboard();
        const auto copied = [&](std::string_view pointer) {
            return copied_name_at(editor, panel, scope, on_label(pointer));
        };
        CHECK(copied("/window/width") == "window.width");
        CHECK(copied("/window/vsync") == "window.vsync");
        CHECK(copied("/startup_scene") == "startup_scene");
        // One it only reads, and one name of a list.
        CHECK(copied("/schema_version") == "schema_version");
        CHECK(copied(project_settings_panel::field_pointer("layers", "1")) == "layers[1]");
        // Over the value as over the label, without editing it.
        REQUIRE(field_in("/window/height") != nullptr);
        const math::vec2 value = field_in("/window/height")->bounds.centre();
        CHECK(copied_name_at(editor, panel, scope, value) == "window.height");
        CHECK(panel.edits_sent() == 0);
        // The folder is not in the file: no menu.
        CHECK(copied("/folder") == "");
        CHECK_FALSE(kit::any_popup_open());
    }

    TEST_CASE("regression - real-window v13-5: at the 340 px dock every label is one line, whole under the pointer") {
        // The real window: at the default layout's 340 px the label slot (what leaves the values their 190 px) cut
        // "Max frame delta seconds", "Forced frame delta seconds" and "Interpolate physics" with nothing to read them
        // whole. They wrapped onto more lines until 2026-12-25; since then every label is one line, and a cut one shows
        // whole in place while the pointer rests on it (#399).
        editor_test::headless_editor editor = {};
        project_settings_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 4000.0f));
        editor_test::ui_kit uiKit;
        const kit::token_set &tokens = uiKit.kit().tokens();
        const kit::text_metrics &metrics = uiKit.kit().metrics();
        frames_at(editor, panel, scope, 340.0f, 2);
        const f32 line = tokens.px(kit::metric::ROW);
        constexpr std::array<std::pair<std::string_view, std::string_view>, 3> LONG = {{
            {"/time/max_frame_delta_seconds", "Max frame delta seconds"},
            {"/time/forced_frame_delta_seconds", "Forced frame delta seconds"},
            {"/time/interpolate_physics", "Interpolate physics"},
        }};
        for (const auto &[pointer, label] : LONG) {
            CAPTURE(pointer);
            const kit::record_item row = record().items()[row_index(pointer)];
            // The record keeps it whole, on one line, and so does the pointer on it.
            CHECK(record().text_of(row) == label);
            CHECK(row.bounds.height() == doctest::Approx(line));
            scope.set_mouse(math::vec2(row.bounds.min.x + 30.0f, row.bounds.centre().y), false);
            frames_at(editor, panel, scope, 340.0f, 2);
            const kit::record_item *revealed = record().find(kit::detail::LABEL_REVEAL_KEY);
            REQUIRE(revealed != nullptr);
            CHECK(record().text_of(*revealed) == label);
            CHECK(revealed->bounds.min.y == doctest::Approx(row.bounds.min.y));
        }
        scope.set_mouse(math::vec2(-1000.0f, -1000.0f), false);
        frames_at(editor, panel, scope, 340.0f, 2);
        CHECK(record().find(kit::detail::LABEL_REVEAL_KEY) == nullptr);
        // The values keep their 190 px.
        const kit::record_item &width = record().items()[row_index("/window/width")];
        CHECK(record().text_of(width) == "Width");
        CHECK(width.bounds.height() == doctest::Approx(line));
        const kit::record_item *widthField = field_in("/window/width");
        REQUIRE(widthField != nullptr);
        CHECK(widthField->bounds.width() >= kit::PROPERTY_VALUES_WIDTH);
        const f32 slot = widthField->bounds.min.x - kit_test::label_gap(tokens) -
          (width.bounds.min.x + tokens.px(kit::metric::ICON_STATUS) + tokens.px(kit::metric::GAP_ROW));
        CHECK(metrics.measure(kit::type_role::BODY, "Max frame delta seconds").x > slot);
        // No row grows with its label.
        for (const kit::record_item &item : record().items()) {
            if (item.kind != kit::widget_kind::PROPERTY_ROW || record().text_of(item).empty()) {
                continue;
            }
            CAPTURE(record().text_of(item));
            CHECK(item.bounds.height() == doctest::Approx(line));
        }
    }

    TEST_CASE("regression - phase4a images-5 the label slot holds the widest label while the values keep 190 px") {
        // The v10 images: sentence-word labels were still cut at the fixed 78 px slot ("Max fixed ste...").
        editor_test::headless_editor editor = {};
        project_settings_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 4000.0f));
        editor_test::ui_kit uiKit;
        const kit::token_set &tokens = uiKit.kit().tokens();
        const kit::text_metrics &metrics = uiKit.kit().metrics();
        // The label slot of a row: from after the status column and its gap to the value's field less the label's gap
        // (editor UX round 2, item 14: the 11 px status column, ICON_STATUS, where the 6 px change dot was).
        const auto label_slot = [&](std::string_view pointer) {
            const kit::rect row = record().items()[row_index(pointer)].bounds;
            const kit::record_item *field = field_in(pointer);
            REQUIRE(field != nullptr);
            const f32 start = row.min.x + tokens.px(kit::metric::ICON_STATUS) + tokens.px(kit::metric::GAP_ROW);
            return field->bounds.min.x - kit_test::label_gap(tokens) - start;
        };
        const f32 longest = metrics.measure(kit::type_role::BODY, "Max fixed steps per frame").x;
        frames_at(editor, panel, scope, 700.0f, 2);
        const f32 wide = label_slot("/time/max_fixed_steps_per_frame");
        CHECK(wide >= longest);
        CHECK(wide > tokens.px(kit::metric::LABEL_WIDTH));
        // Every row shares the slot: a short label's row starts its value where the longest one's does.
        CHECK(label_slot("/window/width") == wide);
        CHECK(field_in("/window/width")->bounds.width() >= kit::PROPERTY_VALUES_WIDTH);
        // No label of the file is wider than the slot.
        for (const kit::record_item &item : record().items()) {
            if (item.kind == kit::widget_kind::PROPERTY_ROW) {
                CAPTURE(record().text_of(item));
                CHECK(metrics.measure(kit::type_role::BODY, record().text_of(item)).x <= wide);
            }
        }
        // A narrower panel holds the slot to what leaves the values 190 px (kit::property_label_room), cutting the
        // longest label.
        frames_at(editor, panel, scope, 360.0f, 2);
        const f32 narrow = label_slot("/time/max_fixed_steps_per_frame");
        CHECK(narrow < longest);
        CHECK(narrow > tokens.px(kit::metric::LABEL_WIDTH));
        CHECK(field_in("/window/width")->bounds.width() >= kit::PROPERTY_VALUES_WIDTH);
        CHECK(field_in("/window/width")->bounds.width() <= kit::PROPERTY_VALUES_WIDTH + 1.0f);
        // Narrower still, the slot keeps the kit's 78 px.
        frames_at(editor, panel, scope, 150.0f, 2);
        CHECK(label_slot("/time/max_fixed_steps_per_frame") == tokens.px(kit::metric::LABEL_WIDTH));
    }

    TEST_CASE("project_settings_panel - a section's divider shows at rest and drags its own rows, its clamp keeps the "
      "widest label") {
        // #327, the owner's failed Inspector check (form 17c): Project settings resizes as the Inspector does, and the
        // divider shows at rest. The panel asks for the widest label's slot; the drag's clamp (values at least 165 px)
        // must not cut it. His round 5 look made the width and the line per section, as the Inspector's components:
        // "I think width should be per component, a single line running from the header bar to the bottom of it's
        // panel, so you can then resize individual components rather than the whole inspector."
        editor_test::headless_editor editor = {};
        project_settings_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 4000.0f));
        editor_test::ui_kit uiKit;
        const kit::token_set &tokens = uiKit.kit().tokens();
        const kit::text_metrics &metrics = uiKit.kit().metrics();
        const std::function<void()> frame = [&] {
            frames_at(editor, panel, scope, 700.0f, 1);
        };
        constexpr std::string_view LONG_ROW = "/time/max_fixed_steps_per_frame";
        constexpr std::string_view SHORT_ROW = "/window/width";
        // Where a row's values begin: its field's left edge.
        const auto values_at = [](std::string_view pointer) -> f32 {
            const kit::record_item *field = field_in(pointer);
            REQUIRE(field != nullptr);
            return field->bounds.min.x;
        };
        frames_at(editor, panel, scope, 700.0f, 2);
        const f32 start = values_at(SHORT_ROW);
        CHECK(values_at(LONG_ROW) == start);
        const kit::rect row = record().items()[row_index(SHORT_ROW)].bounds;
        const f32 gap = kit_test::label_gap(tokens);
        const f32 labels = row.min.x + tokens.px(kit::metric::ICON_STATUS) + tokens.px(kit::metric::GAP_ROW);
        // The slot the panel asked for holds the widest label whole.
        const f32 longest = metrics.measure(kit::type_role::BODY, "Max fixed steps per frame").x;
        CHECK(start - gap - labels >= longest);
        const kit::rect divider{math::vec2(start - gap, row.min.y), math::vec2(start, row.max.y)};
        // The Window section's span: from its header's bottom to the next section's header.
        const kit::rect window = record().items()[section_index("window")].bounds;
        const auto next_header = [&window]() {
            for (const kit::record_item &item : record().items()) {
                if (item.kind == kit::widget_kind::SECTION && item.bounds.min.y > window.max.y) {
                    return item.bounds.min.y;
                }
            }
            return FLT_MAX;
        };
        const f32 below = next_header();
        // One 1 px line2 line down the gap in the Window section (the owner's round 4 look changed this test's per-row
        // rule to one line; his round 5 look made it the section's own, from its header's bottom, line2 under the
        // pointer too: "Keep the line using the dark accent colour, I don't like the changing hovered or clicked.").
        const auto runs = [&tokens, &divider, &window, below](kit::colour_token token) {
            std::vector<kit::rect> found = editor_test::drawn_runs(
              "Project settings/##panel_content",
              tokens.colour(token),
              divider.min.x,
              divider.max.x
            );
            std::erase_if(found, [&window, below](const kit::rect &run) {
                return !(run.max.y > window.min.y && run.min.y < below);
            });
            return found;
        };
        const std::vector<kit::rect> rest = runs(kit::colour_token::LINE2);
        REQUIRE(rest.size() == 1);
        CHECK(rest.front().width() == 1.0f);
        CHECK(rest.front().min.y == window.max.y);
        CHECK(rest.front().max.y >= row.max.y);
        CHECK(rest.front().max.y < below);
        // Under the pointer: the resize arrows, and the line still line2.
        const math::vec2 from(start - gap * 0.5f, row.centre().y);
        scope.set_mouse(from, false);
        frame();
        frame();
        CHECK(ImGui::GetMouseCursor() == ImGuiMouseCursor_ResizeEW);
        const std::vector<kit::rect> lit = runs(kit::colour_token::LINE2);
        REQUIRE(lit.size() == 1);
        CHECK(lit.front().min.y == rest.front().min.y);
        CHECK(lit.front().max.y == rest.front().max.y);
        CHECK(runs(kit::colour_token::FAINT).empty());
        CHECK(runs(kit::colour_token::ACCENT).empty());
        // Dragged far right, the Window section's labels widen until the values keep 165 px; Time's rows keep theirs.
        editor_ui_test::drag_with_mouse(from, from + math::vec2(1000.0f, 0.0f), frame);
        CHECK(values_at(SHORT_ROW) > start);
        CHECK(values_at(LONG_ROW) == start);
        CHECK(field_in(SHORT_ROW)->bounds.width() == doctest::Approx(165.0f).epsilon(0.01));
        // Dragged far left, the labels keep 48 px.
        const math::vec2 wide(values_at(SHORT_ROW) - gap * 0.5f, row.centre().y);
        editor_ui_test::drag_with_mouse(wide, wide - math::vec2(1000.0f, 0.0f), frame);
        CHECK(values_at(SHORT_ROW) - gap - labels == doctest::Approx(48.0f));
        CHECK(values_at(LONG_ROW) == start);
        // Closed and opened again, the panel keeps the split.
        const f32 narrow = values_at(SHORT_ROW);
        panel.set_open(false);
        frame();
        panel.set_open(true);
        frame();
        frame();
        CHECK(values_at(SHORT_ROW) == narrow);
        // A double click gives the widest label its slot back.
        editor_ui_test::double_click(math::vec2(narrow - gap * 0.5f, row.centre().y), frame);
        CHECK(values_at(SHORT_ROW) == start);
        CHECK(values_at(LONG_ROW) == start);
    }

    TEST_CASE("project_settings_panel - a refused edit's note covers its section's line, which stops at the note") {
        // C1 round 5 (management's spec 6, from the owner's "It must not cross headings like the mock-up shows"): a
        // full-width note's own box covers the line, so its text is never crossed.
        editor_test::headless_editor editor = {};
        project_settings_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 4000.0f));
        editor_test::ui_kit uiKit;
        const kit::token_set &tokens = uiKit.kit().tokens();
        frames(editor, panel, scope, 2);
        const testing::log_capture logs;
        REQUIRE_FALSE(panel.apply_setting(
          editor.context(),
          "window",
          "height",
          core::json::init_value(-5).to_document()
        ));
        frames(editor, panel, scope, 2);
        const std::vector<kit::record_item> note = note_lines(row_index("/window/height"), kit::colour_token::ERR);
        REQUIRE_FALSE(note.empty());
        const kit::rect box{note.front().bounds.min, note.back().bounds.max};
        const kit::record_item *field = field_in("/window/height");
        REQUIRE(field != nullptr);
        const f32 gap = kit_test::label_gap(tokens);
        const std::vector<kit::rect> lines = editor_test::drawn_runs(
          "Project settings/##panel_content",
          tokens.colour(kit::colour_token::LINE2),
          field->bounds.min.x - gap,
          field->bounds.min.x
        );
        bool endsAtNote = false;
        for (const kit::rect &line : lines) {
            CHECK_FALSE((line.max.y > box.min.y && line.min.y < box.max.y));
            endsAtNote = endsAtNote || line.max.y == box.min.y;
        }
        CHECK(endsAtNote);
    }

    TEST_CASE("regression - phase4b follow-1 at the 340 px dock a vector's components hold -9.81 whole") {
        // The integration's label slot (the widest label, up to 45 % of the panel) took the values from 224 px to
        // about 150 at the default dock width: gravity's fields shrank to about 35 px and its Y read "-9...".
        // The bundled fonts, as the editor draws with them (found by an editor of its own: before this one).
        const std::array<std::filesystem::path, 1> folders = {editor_test::bundled_font_folder()};
        editor_test::headless_editor editor = {};
        project_settings_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 4000.0f));
        editor_test::ui_kit uiKit;
        REQUIRE(uiKit.kit().applied_theme().has_value());
        CONJURE_REQUIRE_OK(uiKit.kit().type().try_rebuild(*uiKit.kit().applied_theme(), 1.0f, folders));
        uiKit.kit().set_metrics(nullptr);
        const kit::token_set &tokens = uiKit.kit().tokens();
        const kit::text_metrics &metrics = uiKit.kit().metrics();
        frames_at(editor, panel, scope, 340.0f, 3);
        const f32 text = metrics.measure(kit::type_role::MONO, "-9.81").x;
        // A number that needs it takes half the field's padding on both sides before it is cut (fields.cpp), and the
        // spaces between the components (#481) leave gravity needing a little of it.
        for (const std::string_view component : {"x", "y", "z"}) {
            CAPTURE(component);
            const kit::record_item *field = field_in("/physics/gravity", component);
            REQUIRE(field != nullptr);
            const f32 room = field->bounds.width() - tokens.px(kit::metric::PAD_FIELD);
            CHECK(text <= room);
        }
        CHECK(record().text_of(*field_in("/physics/gravity", "y")) == "-9.81");
    }

    TEST_CASE("project_settings_panel - the apply note and an error wrap into whole lines in a narrow panel") {
        // The v10 images: the note was one line cut mid-sentence ("most settings apply when th...").
        editor_test::headless_editor editor = {};
        project_settings_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 4000.0f));
        editor_test::ui_kit uiKit;
        REQUIRE_FALSE(panel.apply_setting(
          editor.context(),
          "window",
          "height",
          core::json::init_value(-5).to_document()
        ));
        for (const f32 width : {700.0f, 300.0f, 180.0f}) {
            CAPTURE(width);
            frames_at(editor, panel, scope, width, 2);
            const kit::kit_context &kit = *kit::current();
            const usize project = section_index(project_settings_panel::PROJECT_SECTION_KEY);
            const kit::rect header = record().items()[project].bounds;
            const f32 padding = kit.tokens().px(kit::metric::PAD_CONTROL);
            const f32 bodyWidth = header.width() - 2.0f * padding;
            const std::vector<kit::record_item> note = note_lines(project, kit::colour_token::FAINT);
            REQUIRE_FALSE(note.empty());
            CHECK(joined(note) == "Apply saves layer and sound group lists together. Other edits save to "
              "project.cnjr at once. Most settings take effect when the project opens next.");
            if (width < 400.0f) {
                CHECK(note.size() > 1);
            }
            // Each line whole inside the body, one under the other.
            f32 previous = header.max.y;
            for (const kit::record_item &line : note) {
                const std::string_view text = record().text_of(line);
                CHECK(kit.metrics().measure(kit::type_role::CAPTION, text).x <= bodyWidth + 0.5f);
                CHECK(line.bounds.min.x >= header.min.x + padding - 0.5f);
                CHECK(line.bounds.min.y >= previous);
                previous = line.bounds.max.y;
            }
            const std::vector<kit::record_item> error =
              note_lines(row_index("/window/height"), kit::colour_token::ERR);
            REQUIRE_FALSE(error.empty());
            CHECK(joined(error) == panel.last_error());
            if (width < 400.0f) {
                CHECK(error.size() > 1);
            }
        }
    }

    TEST_CASE("regression - phase4b follow-7 a word of a wrapped error wider than the body reads whole in a tooltip") {
        // Wrapped, the error lost the tooltip its one cut line had: a first word wider than a narrow panel's body (the
        // member's pointer) was cut with an ellipsis and could be read nowhere.
        editor_test::headless_editor editor = {};
        project_settings_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 4000.0f));
        editor_test::ui_kit uiKit;
        REQUIRE_FALSE(panel.apply_setting(
          editor.context(),
          "time",
          "max_fixed_steps_per_frame",
          core::json::init_value(-5).to_document()
        ));
        frames_at(editor, panel, scope, 180.0f, 2);
        const kit::kit_context &kit = *kit::current();
        const std::vector<kit::record_item> error =
          note_lines(row_index("/time/max_fixed_steps_per_frame"), kit::colour_token::ERR);
        REQUIRE_FALSE(error.empty());
        const kit::record_item &first = error.front();
        // The pointer is wider than the line it is on: cut.
        REQUIRE(kit.metrics().measure(kit::type_role::CAPTION, record().text_of(first)).x > first.bounds.width());
        CHECK_FALSE(label_holds(panel.last_error()));
        scope.set_mouse(first.bounds.centre(), false);
        frames_at(editor, panel, scope, 180.0f, 40);
        bool whole = false;
        for (const kit::record_item &item : record().items()) {
            whole = whole || (item.kind == kit::widget_kind::LABEL && record().text_of(item) == panel.last_error());
        }
        CHECK(whole);
    }

    TEST_CASE("project_settings_panel - every empty section says None, a list or an object alike") {
        // The v10 images: an empty Extensions section showed nothing while an empty Layers said "(none)".
        editor_test::headless_editor editor = {};
        REQUIRE(description(editor).layers.empty());
        REQUIRE(description(editor).extensions.root().size() == 0);
        project_settings_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 4000.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        // The value None after a row, muted BODY in its values column: an empty list member's and an empty section's
        // (whose row has no label) look the same (the v11 images: the section's was a faint CAPTION note).
        const auto none_after = [](usize row) -> const kit::record_item * {
            for (usize index = row + 1; index < record().items().size(); ++index) {
                const kit::record_item &item = record().items()[index];
                if (item.kind == kit::widget_kind::PROPERTY_ROW || item.kind == kit::widget_kind::SECTION) {
                    break;
                }
                if (item.kind == kit::widget_kind::LABEL && record().text_of(item) == "None") {
                    return &item;
                }
            }
            return nullptr;
        };
        CHECK(description(editor).modules.required.empty());
        const kit::record_item *member = none_after(row_index("/modules/required"));
        REQUIRE(member != nullptr);
        for (const std::string_view key : {"layers", "extensions"}) {
            CAPTURE(key);
            const auto note = note_lines(section_index(key), kit::colour_token::FAINT);
            if (key == "layers") {
                CHECK(joined(note) == "Find objects by layer in scripts. Clearing a name keeps its number.");
            } else {
                CHECK(note.empty());
            }
            const usize row = row_index(project_settings_panel::field_pointer(key, "#none"));
            const kit::record_item *none = none_after(row);
            REQUIRE(none != nullptr);
            CHECK(none->role == member->role);
            CHECK(none->text == member->text);
            CHECK(none->text == kit::colour_token::MUTED);
            CHECK(none->bounds.min.x == doctest::Approx(member->bounds.min.x));
            // The row names nothing: its label is empty.
            CHECK(record().text_of(record().items()[row]).empty());
        }
        CHECK_FALSE(label_holds("(none)"));
        // A section with members has no such row.
        CHECK_FALSE(has_row(project_settings_panel::field_pointer("window", "#none")));
    }

    TEST_CASE("regression - phase5 images L a read-only flag reads Yes or No, a choice by its name, not its id") {
        // The v11 images: "Cooked false" (a raw boolean beside checkboxes and the Profiler's "No") and "Export mode
        // framework-dependent" (the file's id).
        editor_test::headless_editor editor = {};
        project_settings_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 4000.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        REQUIRE_FALSE(description(editor).cooked);
        CHECK(value_text_of("/cooked") == "No");
        CHECK_FALSE(label_holds("false"));
        // The GPU validation is a choice of three, each by its name.
        const std::string validation = project_settings_panel::field_pointer("rendering", "gpu_validation");
        for (const auto &[level, name] : {
          std::pair<engine::gpu_validation_level, std::string_view>{engine::gpu_validation_level::OFF, "Off"},
          std::pair<engine::gpu_validation_level, std::string_view>{
            engine::gpu_validation_level::DEBUG_LAYER, "Debug layer"},
          std::pair<engine::gpu_validation_level, std::string_view>{
            engine::gpu_validation_level::GPU_BASED, "GPU based"},
        }) {
            CAPTURE(name);
            const core::json::document chosen = core::json::init_value(engine::to_string(level)).to_document();
            CHECK(panel.apply_setting(editor.context(), "rendering", "gpu_validation", chosen));
            frames(editor, panel, scope, 2);
            const kit::record_item *field = field_in(validation);
            REQUIRE(field != nullptr);
            CHECK(field->kind == kit::widget_kind::DROPDOWN);
            CHECK(record().text_of(*field) == name);
        }
        // The export mode shows its name; choosing the other writes the file's id.
        const kit::record_item *mode = field_in(project_settings_panel::field_pointer("scripting", "export_mode"));
        REQUIRE(mode != nullptr);
        CHECK(record().text_of(*mode) == "Framework-dependent");
        CHECK_FALSE(label_holds("framework-dependent"));
        CHECK(panel.apply_setting(
          editor.context(),
          "scripting",
          "export_mode",
          core::json::init_value("self-contained").to_document()
        ));
        frames(editor, panel, scope, 2);
        mode = field_in(project_settings_panel::field_pointer("scripting", "export_mode"));
        REQUIRE(mode != nullptr);
        CHECK(record().text_of(*mode) == "Self-contained");
    }

    TEST_CASE("project_settings_panel - the aspect ratio is a list, and one the file names beside it shows as it is") {
        editor_test::headless_editor editor = {};
        project_settings_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 4000.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        const std::string pointer = project_settings_panel::field_pointer("window", "aspect_ratio");
        const kit::record_item *field = field_in(pointer);
        REQUIRE(field != nullptr);
        CHECK(field->kind == kit::widget_kind::DROPDOWN);
        CHECK(record().text_of(*field) == "Fill the window");

        ImGui::ActivateItemByID(field->id);
        frames(editor, panel, scope, 2);
        std::vector<std::string> names = {};
        ImGuiID portrait = 0;
        for (const kit::record_item &item : record().items()) {
            if (item.kind == kit::widget_kind::LIST_ROW) {
                names.emplace_back(record().text_of(item));
                portrait = names.back() == "9:16" ? item.id : portrait;
            }
        }
        const std::vector<std::string> expected = {
            "Fill the window", "16:9", "16:10", "4:3", "3:2", "21:9", "1:1", "9:16", "3:4",
        };
        CHECK(names == expected);
        REQUIRE(portrait != 0);
        ImGui::ActivateItemByID(portrait);
        frames(editor, panel, scope, 2);
        CHECK(description(editor).window.aspectRatio == engine::aspect_ratio{9, 16});
        CHECK(panel.edits_sent() == 1);

        const auto apply = [&](std::string_view text) {
            return panel.apply_setting(
              editor.context(), "window", "aspect_ratio", core::json::init_value(text).to_document()
            );
        };
        CHECK(apply("5:4"));
        frames(editor, panel, scope, 2);
        field = field_in(pointer);
        REQUIRE(field != nullptr);
        CHECK(record().text_of(*field) == "5:4");
        CHECK_FALSE(apply("wide"));
        CHECK(description(editor).window.aspectRatio == engine::aspect_ratio{5, 4});
        CHECK(panel.last_error().find("aspect_ratio") != std::string_view::npos);
    }

    TEST_CASE("project_settings_panel - apply_setting edits through project.set_settings, saved and undoable") {
        editor_test::headless_editor editor = {};
        project_settings_panel panel = {};
        const u32 width = description(editor).window.width;
        const usize undoBefore = editor.context().undo().size();
        CHECK(panel.apply_setting(editor.context(), "window", "width", core::json::init_value(1234).to_document()));
        CHECK(panel.edits_sent() == 1);
        CHECK(panel.last_error().empty());
        CHECK(description(editor).window.width == 1234);
        CHECK(editor.context().undo().size() == undoBefore + 1);
        // Saved: the file on disk has it.
        const core::result<engine::project> reloaded = engine::project::load(editor.project_directory());
        CONJURE_REQUIRE_OK(reloaded);
        CHECK(reloaded.value().description().window.width == 1234);
        // The rest of the window section is untouched (a merge patch of the one member).
        CHECK(description(editor).window.height == reloaded.value().description().window.height);

        // A top-level member, and the value already in place sends nothing.
        CHECK(panel.apply_setting(
          editor.context(),
          "",
          "startup_scene",
          core::json::init_value("scenes/test.scene.json").to_document()
        ));
        CHECK(description(editor).startupScene.generic_string() == "scenes/test.scene.json");
        CHECK(panel.apply_setting(
          editor.context(),
          "",
          "startup_scene",
          core::json::init_value("scenes/test.scene.json").to_document()
        ));
        CHECK(panel.apply_setting(editor.context(), "window", "width", core::json::init_value(1234).to_document()));
        CHECK(panel.edits_sent() == 2);

        (void) editor.ok("history.undo");
        CHECK(description(editor).startupScene.empty());
        (void) editor.ok("history.undo");
        CHECK(description(editor).window.width == width);
    }

    TEST_CASE("project_settings_panel - a refused edit keeps the stored value and says why") {
        editor_test::headless_editor editor = {};
        project_settings_panel panel = {};
        const std::string backend(engine::to_string(description(editor).rendering.backend));
        const usize undoBefore = editor.context().undo().size();
        CHECK_FALSE(panel.apply_setting(
          editor.context(),
          "rendering",
          "backend",
          core::json::init_value("teapot").to_document()
        ));
        CHECK(panel.edits_sent() == 1);
        CHECK(panel.last_error().find("/rendering/backend") != std::string::npos);
        CHECK(panel.last_error().find("INVALID_ARGS") != std::string::npos);
        CHECK(engine::to_string(description(editor).rendering.backend) == backend);
        CHECK(editor.context().undo().size() == undoBefore);
        CHECK_FALSE(panel.apply_setting(editor.context(), "", "name", core::json::init_value("").to_document()));
        CHECK_FALSE(description(editor).name.empty());
        // The next good edit clears the error.
        CHECK(panel.apply_setting(editor.context(), "window", "vsync", core::json::init_value(false).to_document()));
        CHECK(panel.last_error().empty());
    }

    TEST_CASE("project_settings_panel - a refused edit's error shows under the row it is about, in the error colour") {
        editor_test::headless_editor editor = {};
        project_settings_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 4000.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        const testing::log_capture logs;
        REQUIRE_FALSE(panel.apply_setting(
          editor.context(),
          "window",
          "height",
          core::json::init_value(-5).to_document()
        ));
        frames(editor, panel, scope, 2);
        // The note is the line (or lines) right after the height row, before the next row, reading the error whole.
        const usize row = row_index("/window/height");
        const std::vector<kit::record_item> note = note_lines(row, kit::colour_token::ERR);
        REQUIRE_FALSE(note.empty());
        CHECK(joined(note) == panel.last_error());
        CHECK(note.front().bounds.min.y >= record().items()[row].bounds.max.y);
        // A good edit takes it away.
        CHECK(panel.apply_setting(editor.context(), "window", "vsync", core::json::init_value(false).to_document()));
        frames(editor, panel, scope, 2);
        CHECK_FALSE(label_holds("INVALID_ARGS"));
    }

    TEST_CASE("project_settings_panel - clearing Title follows Name through rename, Undo, Redo, and reopen") {
        editor_test::headless_editor editor = {};
        project_settings_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 4000.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        type_into(editor, panel, scope, field_id("window", "title"), "My Title");
        CHECK(description(editor).window.title == "My Title");
        const auto empty = core::json::init_value("").to_document();
        SUBCASE("a change to Title outside the editor wins") {
            editor_test::write_project(editor.project_directory(), "editor_test", R"("window":{"title":"Outside"})");
            CHECK_FALSE(panel.apply_setting(editor.context(), "window", "title", empty));
            const auto saved = engine::project::load(editor.project_directory());
            CONJURE_REQUIRE_OK(saved);
            CHECK(saved.value().description().window.title == "Outside");
        }
        SUBCASE("the previous title survives in history") {
            REQUIRE(panel.apply_setting(editor.context(), "window", "title", empty));
            CHECK(description(editor).window.title == description(editor).name);
            REQUIRE(panel.apply_setting(editor.context(), "", "name", core::json::init_value("Next").to_document()));
            CHECK(description(editor).window.title == "Next");
            for (int pass = 0; pass < 2; ++pass) {
                (void) editor.ok("history.undo");
                CHECK(description(editor).window.title == "editor_test");
                (void) editor.ok("history.undo");
                CHECK(description(editor).window.title == "My Title");
                (void) editor.ok("history.redo");
                (void) editor.ok("history.redo");
                const auto reopened = engine::project::load(editor.project_directory());
                CONJURE_REQUIRE_OK(reopened);
                CHECK(reopened.value().description().window.title == "Next");
                CHECK_FALSE(reopened.value().to_json().root()["window"].contains("title"));
            }
        }
    }

    TEST_CASE("project_settings_panel - its fields send one edit when committed") {
        editor_test::headless_editor editor = {};
        project_settings_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 4000.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        const usize undoBefore = editor.context().undo().size();

        SUBCASE("a check box at once") {
            const bool vsync = description(editor).window.vsync;
            const u32 box = field_id("window", "vsync");
            CHECK(field_in("/window/vsync")->kind == kit::widget_kind::CHECKBOX);
            ImGui::ActivateItemByID(box);
            frames(editor, panel, scope, 2);
            CHECK(description(editor).window.vsync != vsync);
            CHECK(panel.edits_sent() == 1);
            CHECK(editor.context().undo().size() == undoBefore + 1);
        }
        SUBCASE("a text field when Enter commits it") {
            CHECK(field_in("/window/title")->kind == kit::widget_kind::TEXT_FIELD);
            type_into(editor, panel, scope, field_id("window", "title"), "Typed title");
            CHECK(description(editor).window.title == "Typed title");
            // One request for the whole edit, not one per character.
            CHECK(panel.edits_sent() == 1);
            CHECK(editor.context().undo().size() == undoBefore + 1);
        }
        SUBCASE("number fields") {
            CHECK(field_in("/window/height")->kind == kit::widget_kind::NUMBER_FIELD);
            type_into(editor, panel, scope, field_id("window", "height"), "1000");
            CHECK(description(editor).window.height == 1000);
            CHECK(panel.edits_sent() == 1);
            type_into(editor, panel, scope, field_id("time", "time_scale"), "0.5");
            CHECK(description(editor).time.timeScale == doctest::Approx(0.5f));
            CHECK(panel.edits_sent() == 2);
        }
        SUBCASE("a component of a vector field") {
            CHECK(field_in("/physics/gravity")->kind == kit::widget_kind::VECTOR_FIELD);
            const kit::record_item *x = field_in("/physics/gravity", "x");
            REQUIRE(x != nullptr);
            type_into(editor, panel, scope, x->id, "-3");
            CHECK(description(editor).physics.gravity.x == doctest::Approx(-3.0f));
            CHECK(panel.edits_sent() == 1);
        }
        SUBCASE("a refused value shows the error and leaves the file") {
            const u32 height = description(editor).window.height;
            type_into(editor, panel, scope, field_id("window", "height"), "-5");
            CHECK(description(editor).window.height == height);
            CHECK_FALSE(panel.last_error().empty());
            CHECK(joined(note_lines(row_index("/window/height"), kit::colour_token::ERR)) == panel.last_error());
            CHECK(editor.context().undo().size() == undoBefore);
        }
        SUBCASE("the same value sends nothing") {
            const std::string title = description(editor).window.title;
            type_into(editor, panel, scope, field_id("window", "title"), title.c_str());
            CHECK(panel.edits_sent() == 0);
            CHECK(editor.context().undo().size() == undoBefore);
        }
        SUBCASE("a choice at once, when another option is picked") {
            const engine::rhi_backend_choice before = description(editor).rendering.backend;
            const engine::rhi_backend_choice other = before == engine::rhi_backend_choice::VULKAN
              ? engine::rhi_backend_choice::AUTO
              : engine::rhi_backend_choice::VULKAN;
            const kit::record_item *choice = field_in("/rendering/backend");
            REQUIRE(choice != nullptr);
            CHECK(choice->kind == kit::widget_kind::DROPDOWN);
            ImGui::ActivateItemByID(choice->id);
            frames(editor, panel, scope, 2);
            // Opening the list sends nothing; its rows name the engine's choices (phase 5: by their names, never the
            // file's spellings), and the choice writes the spelling.
            CHECK(panel.edits_sent() == 0);
            const std::string_view otherName = other == engine::rhi_backend_choice::AUTO ? "Auto" : "Vulkan";
            const kit::record_item *row = nullptr;
            usize rows = 0;
            for (const kit::record_item &item : record().items()) {
                if (item.kind != kit::widget_kind::LIST_ROW) {
                    continue;
                }
                ++rows;
                CHECK(record().text_of(item) != engine::to_string(other));
                // The null device draws nothing, and a project with a window would not open with it.
                CHECK(record().text_of(item) != "Null device");
                if (record().text_of(item) == otherName) {
                    row = &item;
                }
            }
            CHECK(rows == 3);
            REQUIRE(row != nullptr);
            ImGui::ActivateItemByID(row->id);
            frames(editor, panel, scope, 2);
            CHECK(description(editor).rendering.backend == other);
            CHECK(panel.edits_sent() == 1);
            CHECK(editor.context().undo().size() == undoBefore + 1);
        }
    }

    TEST_CASE("project_settings_panel - a number dragged shows its value live and sends one edit when let go") {
        editor_test::headless_editor editor = {};
        project_settings_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 4000.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        const u32 width = description(editor).window.width;
        const kit::rect bounds = field_in("/window/width")->bounds;
        const math::vec2 start(bounds.min.x + 20.0f, bounds.centre().y);
        scope.set_mouse(start, false);
        draw_pinned(editor, panel, scope);
        scope.set_mouse(start, true);
        draw_pinned(editor, panel, scope);
        for (int step = 1; step <= 4; ++step) {
            scope.set_mouse(start + math::vec2(10.0f * static_cast<f32>(step), 0.0f), true);
            draw_pinned(editor, panel, scope);
        }
        // Dragged: the field shows the value moved, and nothing was sent yet.
        CHECK(panel.edits_sent() == 0);
        CHECK(description(editor).window.width == width);
        CHECK(record().text_of(*field_in("/window/width")) != std::to_string(width));
        scope.set_mouse(start + math::vec2(40.0f, 0.0f), false);
        frames(editor, panel, scope, 2);
        CHECK(panel.edits_sent() == 1);
        CHECK(description(editor).window.width > width);
    }

    TEST_CASE("project_settings_panel - the extension sections of modules are shown read only") {
        editor_test::headless_editor_options options = {};
        options.extraProjectJson = R"("extensions": {"flag": true, "count": 3, "my_module": {"level": 1}})";
        editor_test::headless_editor editor(options);
        const std::string stored = description(editor).extensions.to_string(false);
        project_settings_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 4000.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        for (const std::string_view key : {"flag", "count", "my_module"}) {
            CAPTURE(key);
            CHECK(field_in(project_settings_panel::field_pointer("extensions", key)) == nullptr);
        }
        CHECK(label_holds("{\"level\":1}"));
        CHECK(panel.edits_sent() == 0);
        CHECK(description(editor).extensions.to_string(false) == stored);
    }

    TEST_CASE("project_settings_panel - read-only members and lists have no field to edit") {
        editor_test::headless_editor editor = {};
        project_settings_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 4000.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        for (const auto &[section, key] : {
          std::pair<std::string_view, std::string_view>{"", "assets_root"},
          std::pair<std::string_view, std::string_view>{"", "engine_version"},
          std::pair<std::string_view, std::string_view>{"", "folder"},
          std::pair<std::string_view, std::string_view>{"modules", "search_paths"},
        }) {
            CAPTURE(key);
            CHECK(field_in(project_settings_panel::field_pointer(section, key)) == nullptr);
        }
        // The layer names: a row per name, labelled with its number, none a field.
        for (usize index = 0; index < description(editor).layers.size(); ++index) {
            CHECK(field_in(project_settings_panel::field_pointer("layers", std::to_string(index))) == nullptr);
        }
        CHECK(panel.edits_sent() == 0);
    }

    TEST_CASE("project_settings_panel - the game UI section edits its registry, default font and text limits") {
        editor_test::headless_editor editor = {};
        project_settings_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 4000.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        const kit::record_item *section = record().find("ui");
        REQUIRE(section != nullptr);
        CHECK(section->kind == kit::widget_kind::SECTION);
        for (const std::string_view key : {"registry", "default_font"}) {
            CAPTURE(key);
            const kit::record_item *field = field_in(project_settings_panel::field_pointer("ui", key));
            REQUIRE(field != nullptr);
            CHECK(field->kind == kit::widget_kind::TEXT_FIELD);
        }
        const kit::record_item *engineFont =
          field_in(project_settings_panel::field_pointer("ui", "engine_font_fallback"));
        REQUIRE(engineFont != nullptr);
        CHECK(engineFont->kind == kit::widget_kind::CHECKBOX);
        const kit::record_item *group = record().find("/ui/text");
        REQUIRE(group != nullptr);
        CHECK(group->kind == kit::widget_kind::PROPERTY_GROUP);
        for (const std::string_view name : {"dynamic_pool_pages", "rasterise_per_frame"}) {
            CAPTURE(name);
            const auto *number = field_in(project_settings_panel::field_pointer("ui/text", name));
            REQUIRE(number != nullptr);
            CHECK(number->kind == kit::widget_kind::NUMBER_FIELD);
        }
        const std::filesystem::path file = editor.project_directory() / "project.cnjr";
        const std::string original = editor_test::read_text_file(file);
        CHECK(panel.apply_setting(
          editor.context(),
          "ui",
          "registry",
          core::json::init_value("assets://ui/game.uiregistry.json").to_document()
        ));
        CHECK(description(editor).ui.registry == "assets://ui/game.uiregistry.json");
        CHECK(panel.apply_setting(
          editor.context(),
          "ui",
          "default_font",
          core::json::init_value("engine://fonts/inter/inter.font.json").to_document()
        ));
        CHECK(description(editor).ui.defaultFont == "engine://fonts/inter/inter.font.json");

        // Each edit wrote the whole file in the editor's spelling; undoing both writes the file back byte for byte.
        CHECK(editor_test::read_text_file(file) != original);
        (void) editor.ok("history.undo");
        (void) editor.ok("history.undo");
        CHECK(description(editor).ui.registry.empty());
        CHECK(editor_test::read_text_file(file) == original);
    }

    TEST_CASE("regression - #309 nested text limits use the loader and Undo restores the original bytes") {
        editor_test::headless_editor editor = {};
        project_settings_panel panel = {};
        const auto file = editor.project_directory() / "project.cnjr";
        const auto original = editor_test::read_text_file(file);
        const auto before = editor.context().undo().size();
        const auto edit = [&](std::string_view key, core::json::init_value value) {
            return panel.apply_setting(editor.context(), "ui/text", key, value.to_document());
        };
        CHECK(project_settings_panel::field_pointer("physics/detail", "a/b~c") == "/physics/detail/a~1b~0c");
        constexpr std::string_view PAGES = "dynamic_pool_pages";
        constexpr std::string_view RATE = "rasterise_per_frame";
        CHECK(edit(PAGES, 1));
        const auto first = editor_test::read_text_file(file);
        CHECK(description(editor).ui.text.dynamicPoolPages == 1);
        CHECK(description(editor).ui.text.rasterisePerFrame == 256);
        CHECK(edit(RATE, 42));
        CHECK(edit(RATE, 42));
        CHECK(editor.context().undo().size() == before + 2);
        CHECK(panel.edits_sent() == 2);
        const auto second = editor_test::read_text_file(file);
        const auto reopened = engine::project::load(editor.project_directory());
        CONJURE_REQUIRE_OK(reopened);
        CHECK(reopened.value().description().ui.text.dynamicPoolPages == 1);
        CHECK(reopened.value().description().ui.text.rasterisePerFrame == 42);
        CHECK_FALSE(edit(PAGES, 0));
        CHECK_FALSE(edit(PAGES, 16384));
        CHECK_FALSE(edit(PAGES, 1.5));
        CHECK(panel.last_error().find("/ui/text/dynamic_pool_pages") != std::string_view::npos);
        CHECK_FALSE(edit(RATE, 0));
        CHECK_FALSE(edit(RATE, u64{4294967296}));
        CHECK(panel.last_error().find("/ui/text/rasterise_per_frame") != std::string_view::npos);
        CHECK(editor.context().undo().size() == before + 2);
        CHECK(editor_test::read_text_file(file) == second);
        (void) editor.ok("history.undo");
        CHECK(editor_test::read_text_file(file) == first);
        (void) editor.ok("history.undo");
        CHECK(editor_test::read_text_file(file) == original);
        (void) editor.ok("history.redo");
        (void) editor.ok("history.redo");
        CHECK(editor_test::read_text_file(file) == second);
        CHECK(edit(PAGES, 16383));
        CHECK(edit(RATE, u64{4294967295}));
        CHECK(description(editor).ui.text.dynamicPoolPages == 16383);
        CHECK(description(editor).ui.text.rasterisePerFrame == u32{4294967295});
    }

    TEST_CASE("regression - #324 include commits preserve the next edit and invalidate shifted rows") {
        editor_test::headless_editor_options options = {};
        options.extraProjectJson = R"("assets":{"always_include":["assets://a.bytes","assets://b.bytes"]})";
        editor_test::headless_editor editor(options);
        project_settings_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 4000.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        ImGuiIO &io = ImGui::GetIO();
        const u32 first = field_id("assets/always_include", "0");
        const u32 second = field_id("assets/always_include", "1");
        const u32 blank = field_id("assets", "always_include");
        const auto before = editor.context().undo().size();
        const std::string a = "assets://a.bytes";
        const std::string b = "assets://b.bytes";
        const std::string c = "assets://c.bytes";
        const std::string d = "assets://d.bytes";
        const auto type = [&](const std::string &path) {
            io.AddKeyEvent(ImGuiMod_Ctrl, true);
            io.AddKeyEvent(ImGuiKey_A, true);
            draw_pinned(editor, panel, scope);
            io.AddKeyEvent(ImGuiKey_A, false);
            io.AddKeyEvent(ImGuiMod_Ctrl, false);
            io.AddInputCharactersUTF8(path.c_str());
            draw_pinned(editor, panel, scope);
        };
        const auto begin = [&](u32 id) {
            ImGui::ActivateItemByID(id);
            ImGui::GetCurrentContext()->NavNextActivateFlags = ImGuiActivateFlags_PreferInput;
            frames(editor, panel, scope, 2);
            REQUIRE(ImGui::GetActiveID() == id);
            type(c);
        };
        const auto submit = [&]() {
            io.AddKeyEvent(ImGuiKey_Enter, true);
            draw_pinned(editor, panel, scope);
            io.AddKeyEvent(ImGuiKey_Enter, false);
            frames(editor, panel, scope, 2);
        };
        const auto client = [&]() {
            (void) editor.ok("project.set_settings", core::json::object({
              {"settings", core::json::object({{"assets", core::json::object({
                {"always_include", core::json::array({b, a})}
              })}})}
            }));
            frames(editor, panel, scope, 2);
        };
        SUBCASE("a click commits the first field and edits the second on that same click") {
            begin(first);
            const auto *field = field_in("/assets/always_include/1");
            REQUIRE(field != nullptr);
            const auto at = field->bounds.centre();
            scope.set_mouse(at, false);
            draw_pinned(editor, panel, scope);
            scope.set_mouse(at, true);
            draw_pinned(editor, panel, scope);
            scope.set_mouse(at, false);
            frames(editor, panel, scope, 2);
            CHECK(description(editor).alwaysInclude == std::vector<std::string>{c, b});
            REQUIRE(field_id("assets/always_include", "1") == second);
            REQUIRE(ImGui::GetActiveID() == second);
            type(d);
            submit();
            CHECK(description(editor).alwaysInclude == std::vector<std::string>{c, d});
        }
        usize steps = 2;
        SUBCASE("the menu opened on the next row survives a commit and a move invalidates its index") {
            begin(first);
            right_click_at(editor, panel, scope, on_label("/assets/always_include/1"));
            CHECK(description(editor).alwaysInclude == std::vector<std::string>{c, b});
            const auto *item = record().find("Move up");
            REQUIRE(item != nullptr);
            ImGui::ActivateItemByID(item->id);
            frames(editor, panel, scope, 2);
            CHECK(description(editor).alwaysInclude == std::vector<std::string>{b, c});
            CHECK(field_id("assets/always_include", "0") != first);
        }
        SUBCASE("removing an entry retires its index and keeps the blank slot") {
            right_click_at(editor, panel, scope, on_label("/assets/always_include/0"));
            const auto *item = record().find("Remove");
            REQUIRE(item != nullptr);
            ImGui::ActivateItemByID(item->id);
            frames(editor, panel, scope, 2);
            CHECK(description(editor).alwaysInclude == std::vector<std::string>{b});
            CHECK(field_id("assets/always_include", "0") != first);
            steps = 1;
        }
        SUBCASE("Enter leaves the same Add asset slot ready for the next path") {
            begin(blank);
            submit();
            REQUIRE(field_id("assets", "always_include") == blank);
            CHECK(field_id("assets/always_include", "0") == first);
            type_into(editor, panel, scope, blank, d.c_str());
            CHECK(description(editor).alwaysInclude == std::vector<std::string>{a, b, c, d});
        }
        SUBCASE("Enter on the submitted Add asset slot starts the next edit from keyboard focus") {
            io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
            ImGuiContext &context = *ImGui::GetCurrentContext();
            // Start as if the keyboard reached the slot. After this first edit only keys and text follow.
            context.NavCursorVisible = true;
            begin(blank);
            submit();
            REQUIRE(description(editor).alwaysInclude == std::vector<std::string>{a, b, c});
            REQUIRE(editor.context().undo().size() == before + 1);
            REQUIRE(field_id("assets", "always_include") == blank);
            REQUIRE(context.NavId == blank);
            REQUIRE(ImGui::GetActiveID() == 0);

            // The next Enter acts on whichever item retained focus after the list grew.
            io.AddKeyEvent(ImGuiKey_Enter, true);
            draw_pinned(editor, panel, scope);
            io.AddKeyEvent(ImGuiKey_Enter, false);
            frames(editor, panel, scope, 2);
            REQUIRE(ImGui::GetActiveID() == blank);
            io.AddInputCharactersUTF8(d.c_str());
            draw_pinned(editor, panel, scope);
            submit();
            CHECK(description(editor).alwaysInclude == std::vector<std::string>{a, b, c, d});
            CHECK(context.NavId == blank);
        }
        SUBCASE("a client changes the list while Add asset holds uncommitted text") {
            begin(blank);
            client();
            REQUIRE(field_id("assets/always_include", "0") != first);
            REQUIRE(field_id("assets", "always_include") == blank);
            REQUIRE(ImGui::GetActiveID() == blank);
            submit();
            CHECK(description(editor).alwaysInclude == std::vector<std::string>{b, a, c});
        }
        SUBCASE("a client changes the edited row and the old text cannot replace it") {
            begin(first);
            client();
            REQUIRE(field_id("assets/always_include", "0") != first);
            submit();
            CHECK(description(editor).alwaysInclude == std::vector<std::string>{b, a});
            CHECK(panel.edits_sent() == 0);
            CHECK(editor.context().undo().size() == before + 1);
            return;
        }
        CHECK(field_id("assets", "always_include") == blank);
        CHECK(editor.context().undo().size() == before + steps);
    }

    TEST_CASE("project_settings_panel - #487 scene choices use paths and file conflicts refuse Clear") {
        editor_test::headless_editor editor = {};
        project_settings_panel panel = {};
        (void) editor.ok("scene.save");
        CONJURE_REQUIRE_OK(editor.context().asset_database()->scan());
        REQUIRE(panel.apply_setting(
          editor.context(), "", "startup_scene", core::json::init_value("").to_document()
        ));
        imgui_frame_scope scope(math::vec2(1280.0f, 4000.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        const auto click = [&](std::string_view pointer, std::string_view button) {
            const auto &row = record().items()[row_index(pointer)];
            const auto items = record().items();
            const auto found = std::ranges::find_if(items, [&](const kit::record_item &item) {
                return record().key_of(item) == button && row.bounds.contains(item.bounds.centre());
            });
            REQUIRE(found != items.end());
            ImGui::ActivateItemByID(found->id);
            frames(editor, panel, scope, 2);
        };
        const auto before = editor.context().undo().size();
        const auto file = editor.project_directory() / "project.json";
        const auto original = editor_test::read_text_file(file);
        click("/startup_scene", "slot_list");
        const auto items = record().items();
        const auto scene = std::ranges::find_if(items, [&](const kit::record_item &item) {
            return item.kind == kit::widget_kind::LIST_ROW &&
              record().text_of(item).find("test") != std::string_view::npos;
        });
        REQUIRE(scene != items.end());
        ImGui::ActivateItemByID(scene->id);
        frames(editor, panel, scope, 2);
        const auto selected = editor_test::read_text_file(file);
        CHECK(engine::detail::startup_scene_asset_path(description(editor).startupScene) == editor_test::TEST_SCENE);
        REQUIRE(editor.context().undo().size() == before + 1);
        SUBCASE("clear and restore") {
            click("/startup_scene", "slot_clear");
            CHECK(description(editor).startupScene.empty());
            CHECK(editor.context().undo().size() == before + 2);
            (void) editor.ok("history.undo");
            CHECK(editor_test::read_text_file(file) == selected);
            (void) editor.ok("history.undo");
            CHECK(editor_test::read_text_file(file) == original);
            (void) editor.ok("history.redo");
            CHECK(editor_test::read_text_file(file) == selected);
        }
        SUBCASE("outside edit") {
            const auto outsideScene = R"("startup_scene":"other.scene.json")";
            editor_test::write_project(editor.project_directory(), "editor_test", outsideScene);
            const auto outside = editor_test::read_text_file(file);
            click("/startup_scene", "slot_clear");
            CHECK(editor_test::read_text_file(file) == outside);
            CHECK(editor.context().undo().size() == before + 1);
            CHECK_FALSE(panel.last_error().empty());
        }
    }

    TEST_CASE("project_settings_panel - #487 X removes only the chosen broken include and Undo keeps duplicates") {
        editor_test::headless_editor_options options = {};
        options.extraProjectJson = R"("assets":{"always_include":["assets://a.bytes","assets://a.bytes"]})";
        editor_test::headless_editor editor(options);
        project_settings_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 4000.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        const auto before = editor.context().undo().size();
        const auto items = record().items();
        const auto clear = [&](std::string_view pointer) {
            const auto row = items[row_index(pointer)].bounds;
            return std::ranges::find_if(items, [&](const kit::record_item &item) {
                return record().key_of(item) == "slot_clear" && row.contains(item.bounds.centre());
            });
        };
        CHECK(clear("/assets/always_include") == items.end());
        const auto second = clear("/assets/always_include/1");
        REQUIRE(second != items.end());
        ImGui::ActivateItemByID(second->id);
        frames(editor, panel, scope, 2);
        CHECK(description(editor).alwaysInclude == std::vector<std::string>{"assets://a.bytes"});
        CHECK(editor.context().undo().size() == before + 1);
        (void) editor.ok("history.undo");
        CHECK(description(editor).alwaysInclude == std::vector<std::string>{"assets://a.bytes", "assets://a.bytes"});
    }
    TEST_CASE("regression - #324 include rows preserve missing entries and duplicates through edits and Undo") {
        editor_test::headless_editor_options options = {};
        options.extraProjectJson = R"("assets":{"always_include":["assets://a.bytes","assets://a.bytes"]})";
        editor_test::headless_editor editor(options);
        project_settings_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 4000.0f));
        editor_test::ui_kit uiKit;
        const auto file = editor.project_directory() / "project.cnjr";
        const auto original = editor_test::read_text_file(file);
        const auto before = editor.context().undo().size();
        frames(editor, panel, scope, 2);
        const auto include_slots = [] {
            usize slots = 0;
            bool include = false;
            for (const auto &item : record().items()) {
                if (item.kind == kit::widget_kind::PROPERTY_ROW) {
                    include = record().key_of(item).starts_with("/assets/always_include");
                }
                if (include && item.kind == kit::widget_kind::ASSET_SLOT) {
                    ++slots;
                }
            }
            return slots;
        };
        CHECK(record().count(kit::widget_kind::ASSET_SLOT) == 6);
        CHECK(include_slots() == 3);
        const auto *missing = field_in("/assets/always_include/0");
        REQUIRE(missing != nullptr);
        CHECK(missing->text == kit::colour_token::WARNING);
        CHECK(editor_test::read_text_file(file) == original);
        CHECK(panel.edits_sent() == 0);

        const auto type = [&](std::string_view pointer, const char *path) {
            const auto *field = field_in(pointer);
            REQUIRE(field != nullptr);
            REQUIRE(field->kind == kit::widget_kind::TEXT_FIELD);
            type_into(editor, panel, scope, field->id, path);
        };
        const auto menu = [&](std::string_view pointer, std::string_view action) {
            right_click_at(editor, panel, scope, on_label(pointer));
            const auto *item = record().find(action);
            REQUIRE(item != nullptr);
            ImGui::ActivateItemByID(item->id);
            frames(editor, panel, scope, 2);
        };
        const auto listed = [&]() {
            return description(editor).alwaysInclude;
        };
        const std::string a = "assets://a.bytes";
        const std::string b = "assets://b.bytes";
        const std::string c = "assets://c.bytes";
        CHECK(listed() == std::vector<std::string>{a, a});
        type("/assets/always_include", "invalid");
        CHECK_FALSE(panel.last_error().empty());
        CHECK_FALSE(panel.apply_setting(editor.context(), "assets", "always_include", core::json::array({""})));
        CHECK_FALSE(panel.apply_setting(editor.context(), "assets", "always_include", core::json::array({1})));
        CHECK(editor_test::read_text_file(file) == original);
        CHECK(editor.context().undo().size() == before);
        type("/assets/always_include", b.c_str());
        CHECK(listed() == std::vector<std::string>{a, a, b});
        type("/assets/always_include/1", c.c_str());
        CHECK(listed() == std::vector<std::string>{a, c, b});
        menu("/assets/always_include/1", "Move up");
        CHECK(listed() == std::vector<std::string>{c, a, b});
        menu("/assets/always_include/1", "Move down");
        CHECK(listed() == std::vector<std::string>{c, b, a});
        menu("/assets/always_include/0", "Remove");
        CHECK(listed() == std::vector<std::string>{b, a});
        CHECK(editor.context().undo().size() == before + 5);
        const auto reopened = engine::project::load(editor.project_directory());
        CONJURE_REQUIRE_OK(reopened);
        CHECK(reopened.value().description().alwaysInclude == listed());
        for (int index = 0; index < 5; ++index) {
            (void) editor.ok("history.undo");
        }
        CHECK(editor_test::read_text_file(file) == original);
        for (int index = 0; index < 5; ++index) {
            (void) editor.ok("history.redo");
        }
        CHECK(listed() == std::vector<std::string>{b, a});
        frames(editor, panel, scope, 2);
        menu("/assets/always_include/0", "Remove");
        menu("/assets/always_include/0", "Remove");
        CHECK(listed().empty());
        CHECK(record().count(kit::widget_kind::ASSET_SLOT) == 4);
        CHECK(include_slots() == 1);
    }

    TEST_CASE("regression - #324 a drop adds a code-only export root once and a row drop replaces it") {
        editor_test::headless_editor editor = {};
        project_settings_panel panel = {};
        (void) editor.ok("scene.save");
        REQUIRE(panel.apply_setting(
          editor.context(), "", "startup_scene", core::json::init_value(editor_test::TEST_SCENE).to_document()
        ));
        constexpr std::string_view BONUS = "assets://bonus.bytes";
        CONJURE_REQUIRE_OK(editor.context().filesystem().write_text_file(BONUS, "bonus"));
        CONJURE_REQUIRE_OK(editor.context().asset_database()->scan());
        const auto export_has_bonus = [&](std::string_view folder) {
            const auto directory = editor.project_directory() / folder;
            (void) editor.ok("project.export", core::json::object({
              {"directory", directory.generic_string()}, {"copyRuntime", false}, {"publishManaged", false},
            }));
            core::vfs::native_file_system files(directory / "cooked", true);
            assets::pack_reader pack = {};
            CONJURE_REQUIRE_OK(pack.open(files, "content.cpak"));
            return pack.find_by_name(BONUS) != nullptr;
        };
        imgui_frame_scope scope(math::vec2(1280.0f, 4000.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        const auto drop = [&](std::string_view pointer, std::string_view path) {
            const auto info = editor.ok("asset.info", core::json::object({{"asset", path}}));
            const auto *field = field_in(pointer);
            REQUIRE(field != nullptr);
            const auto point = field->bounds.centre();
            editor_ui_test::drop_asset(
              editor, panel, scope, info.root()["uuid"].as_string(), point, math::vec2(700.0f, 4000.0f)
            );
        };
        const auto before = editor.context().undo().size();
        drop("/assets/always_include", BONUS);
        REQUIRE(description(editor).alwaysInclude.size() == 1);
        CHECK(description(editor).alwaysInclude.front() == BONUS);
        CHECK(editor.context().undo().size() == before + 1);
        {
            const testing::log_capture logs = {};
            drop("/assets/always_include", BONUS);
            const auto messages = logs.messages();
            CHECK(std::count_if(messages.begin(), messages.end(), [](const std::string &line) {
                return line.find("bonus.bytes") != std::string::npos && line.find("already") != std::string::npos;
            }) == 1);
        }
        CHECK(description(editor).alwaysInclude.size() == 1);
        CHECK(editor.context().undo().size() == before + 1);
        CHECK(export_has_bonus("with"));
        drop("/assets/always_include/0", editor_test::TEST_SCENE);
        REQUIRE(description(editor).alwaysInclude.size() == 1);
        CHECK(description(editor).alwaysInclude.front() == editor_test::TEST_SCENE);
        CHECK(editor.context().undo().size() == before + 2);
        CHECK_FALSE(export_has_bonus("without"));
    }

    TEST_CASE("project_settings_panel - the sections run across the panel from edge to edge") {
        editor_test::headless_editor editor = {};
        project_settings_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 4000.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        const ImGuiWindow *content = editor_test::find_window_containing("Project settings/##panel_content");
        REQUIRE(content != nullptr);
        REQUIRE(content->ParentWindow != nullptr);
        CHECK(content->Pos.x - content->ParentWindow->InnerRect.Min.x == doctest::Approx(0.0f));
    }

    TEST_CASE("project_settings_panel - zero canary vertices and zero stock items in every built-in theme at 100 and "
      "150 % [kit_conformance]") {
        editor_test::headless_editor editor = {};
        project_settings_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 4000.0f));
        editor_test::ui_kit uiKit;
        (void) panel.apply_setting(editor.context(), "window", "height", core::json::init_value(-5).to_document());
        frames(editor, panel, scope, 2);
        // The backend's list open too.
        ImGui::ActivateItemByID(field_id("rendering", "backend"));
        frames(editor, panel, scope, 2);
        REQUIRE(record().count(kit::widget_kind::LIST_ROW) == 3);
        kit_test::kit_probe_scope probe;
        for (const std::string_view name : kit_test::builtin_theme_names()) {
            editor.context().user_settings().activeTheme = std::string(name);
            editor.context().sync_themes();
            REQUIRE(editor.context().themes().active().name == name);
            for (const f32 scale : {1.0f, 1.5f}) {
                CAPTURE(name);
                CAPTURE(scale);
                uiKit.kit().apply_theme(editor.context().themes().active(), scale);
                draw_pinned(editor, panel, scope);
                probe.reset();
                draw_pinned(editor, panel, scope);
                CHECK(kit_test::canary_vertices() == 0);
                CHECK(probe.stock_items() == 0);
                CHECK(probe.stock_labels().empty());
                CHECK(probe.kit_items() > 0);
                CHECK(uiKit.kit().canary_warnings() == 0);
            }
        }
    }
}

TEST_SUITE("editor/ui/panels/project_settings_panel") {
    TEST_CASE("regression - phase5 images v12-7 a number shows its unit: 343 m/s, 1600 px, the Doppler factor bare") {
        // The v12 images: "Speed of sound 343" and "Doppler factor 0" showed no unit, against the unit rule (3.16.12):
        // a number's unit follows it after a space. The speed of sound is in metres per second and the window's size
        // in pixels; the Doppler factor is a factor, with no unit.
        editor_test::headless_editor editor = {};
        project_settings_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 4000.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        const auto shown = [](std::string_view section, std::string_view key) {
            const kit::record_item *field = field_in(project_settings_panel::field_pointer(section, key));
            REQUIRE_MESSAGE(field != nullptr, key);
            CHECK(field->kind == kit::widget_kind::NUMBER_FIELD);
            return std::string(record().text_of(*field));
        };
        const std::string speed = shown("audio", "speed_of_sound");
        CHECK(speed.starts_with("343"));
        CHECK(speed.ends_with("m/s"));
        const std::string doppler = shown("audio", "doppler_factor");
        CHECK(doppler.find_first_not_of("0123456789.-") == std::string::npos);
        CHECK(shown("window", "width").ends_with("px"));
        CHECK(shown("window", "height").ends_with("px"));
        // The unit is never part of the value: typed over, the field edits the number alone.
        const core::json::document slower = core::json::init_value(340.5).to_document();
        (void) panel.apply_setting(editor.context(), "audio", "speed_of_sound", slower);
        frames(editor, panel, scope, 2);
        CHECK(shown("audio", "speed_of_sound").starts_with("340.5"));
        CHECK(shown("audio", "speed_of_sound").ends_with("m/s"));
    }

    TEST_CASE("regression - prelanding kit-3 every number with a unit shows it: the sample rate in Hz, physics' in m") {
        // The review: the unit rule reached three settings only, so "Sample rate 48000" read bare beside "Speed of
        // sound 343 m/s". The sample rate is in hertz; the physics section's distances (when the file has them) in
        // metres and its sleep threshold in metres per second; the unitless and self-naming ones stay bare.
        editor_test::headless_editor editor = {};
        project_settings_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 4000.0f));
        editor_test::ui_kit uiKit;
        const core::json::document distance = core::json::init_value(0.02).to_document();
        const core::json::document threshold = core::json::init_value(0.03).to_document();
        REQUIRE(panel.apply_setting(editor.context(), "physics", "speculative_contact_distance", distance));
        REQUIRE(panel.apply_setting(editor.context(), "physics", "penetration_slop", distance));
        REQUIRE(panel.apply_setting(editor.context(), "physics", "point_velocity_sleep_threshold", threshold));
        frames(editor, panel, scope, 2);
        const auto shown = [](std::string_view section, std::string_view key) {
            const kit::record_item *field = field_in(project_settings_panel::field_pointer(section, key));
            REQUIRE_MESSAGE(field != nullptr, key);
            CHECK(field->kind == kit::widget_kind::NUMBER_FIELD);
            return std::string(record().text_of(*field));
        };
        const std::string rate = shown("audio", "sample_rate");
        CHECK(rate.starts_with("48000"));
        CHECK(rate.ends_with(" Hz"));
        CHECK(shown("physics", "speculative_contact_distance").ends_with(" m"));
        CHECK(shown("physics", "penetration_slop").ends_with(" m"));
        CHECK(shown("physics", "point_velocity_sleep_threshold").ends_with(" m/s"));
        // Bare: a gain, a count, a factor.
        constexpr std::array<std::pair<std::string_view, std::string_view>, 3> BARE = {{
            {"audio", "master_gain"},
            {"physics", "max_bodies"},
            {"audio", "doppler_factor"},
        }};
        for (const auto &[section, key] : BARE) {
            CAPTURE(key);
            const std::string bare = shown(section, key);
            CHECK(bare.find_first_not_of("0123456789.-") == std::string::npos);
        }
    }
}

TEST_SUITE("editor/ui/panels/project_settings_panel") {
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER

    TEST_CASE("project_settings_panel - the rendering section's Defaults rows exist for every reflected field with no "
      "key in the file (26 drawn, FXAA subpixel hidden while post is none)") {
        editor_test::headless_editor editor = {};
        REQUIRE_FALSE(description(editor).renderingSection.root().contains("defaults"));
        project_settings_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 4000.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        // The Defaults group after the engine keys, holding the four groups in the renderer's order, all open.
        const usize defaults = group_index(project_settings_panel::DEFAULTS_KEY);
        CHECK(record().text_of(record().items()[defaults]) == "Defaults");
        CHECK(defaults > row_index("/rendering/gpu_validation"));
        constexpr std::array<std::pair<std::string_view, std::string_view>, 4> GROUPS = {{
            {"post_process", "Post process"},
            {"shadows", "Shadows"},
            {"ssao", "Ambient occlusion"},
            {"anti_aliasing", "Anti-aliasing"},
        }};
        usize previous = defaults;
        for (const auto &[key, title] : GROUPS) {
            CAPTURE(key);
            const usize group = group_index(key);
            CHECK(record().text_of(record().items()[group]) == title);
            CHECK(group > previous);
            previous = group;
        }
        // Every reflected field but the FXAA subpixel (post is none): 12 + 8 + 4 + 2 rows, each counted as drawn.
        CHECK(default_rows_drawn() == 26);
        CHECK_FALSE(has_row(default_row("anti_aliasing", "fxaa_subpixel")));
        CHECK_FALSE(has_row("/rendering/defaults"));
        // Labels in sentence words with the rendering acronyms; values from the live defaults, by field kind.
        const auto label_of = [](std::string_view pointer) {
            return std::string(record().text_of(record().items()[row_index(pointer)]));
        };
        CHECK(label_of(default_row("post_process", "manual_ev100")) == "Manual EV100");
        CHECK(label_of(default_row("anti_aliasing", "msaa_sample_count")) == "MSAA sample count");
        CHECK(label_of(default_row("anti_aliasing", "post")) == "Post");
        CHECK(label_of(default_row("shadows", "pcf_radius_texels")) == "PCF radius texels");
        CHECK(label_of(default_row("ssao", "radius")) == "Radius");
        const auto value_of = [](std::string_view pointer, kit::widget_kind kind) {
            const kit::record_item *field = field_in(pointer);
            REQUIRE_MESSAGE(field != nullptr, pointer);
            CHECK(field->kind == kind);
            return std::string(record().text_of(*field));
        };
        CHECK(value_of(default_row("post_process", "bloom_intensity"), kit::widget_kind::NUMBER_FIELD) == "0.04");
        CHECK(value_of(default_row("post_process", "tonemap"), kit::widget_kind::DROPDOWN) == "ACES fitted");
        CHECK(value_of(default_row("shadows", "cascade_count"), kit::widget_kind::NUMBER_FIELD) == "4");
        CHECK(value_of(default_row("shadows", "default_filter"), kit::widget_kind::DROPDOWN) == "PCF");
        CHECK(value_of(default_row("anti_aliasing", "msaa_sample_count"), kit::widget_kind::DROPDOWN) == "Off");
        CHECK(value_of(default_row("anti_aliasing", "post"), kit::widget_kind::DROPDOWN) == "None");
        CHECK(field_in(default_row("ssao", "enabled"))->kind == kit::widget_kind::CHECKBOX);
        CHECK(panel.edits_sent() == 0);
        // The tooltip, over the row's value as over its label: what the setting does and, with no key in the file, the
        // engine's default as the row's own value reads.
        const auto shows = [&](std::string_view group, std::string_view key, const std::string &text) {
            CAPTURE(key);
            hover_row(editor, panel, scope, default_row(group, key));
            CHECK(tooltip_text() == text);
        };
        using post_process = renderer::post_process_settings;
        const std::string line = "\nThis is the engine's default: ";
        shows("post_process", "bloom_intensity", field_help<post_process>("bloomIntensity") + line + "0.04.");
        shows("post_process", "tonemap", field_help<post_process>("tonemap") + line + "ACES fitted.");
        const std::string ssao = renderer::ssao_settings{}.enabled ? "On." : "Off.";
        shows("ssao", "enabled", field_help<renderer::ssao_settings>("enabled") + line + ssao);
        shows("shadows", "distance", field_help<renderer::shadow_settings>("distance") + line + "100.");
        // The Defaults group and the four groups inside say what they are for.
        const auto group_shows = [&](std::string_view section, std::string_view key) {
            CAPTURE(key);
            const std::string_view text = help::setting_text(section, key);
            REQUIRE_FALSE(text.empty());
            const kit::rect bounds = record().items()[group_index(key)].bounds;
            scope.set_mouse(math::vec2(bounds.min.x + 40.0f, bounds.centre().y), false);
            frames(editor, panel, scope, 40);
            CHECK(tooltip_text() == text);
        };
        group_shows("rendering", project_settings_panel::DEFAULTS_KEY);
        for (const auto &[key, title] : GROUPS) {
            group_shows("rendering.defaults", key);
        }
        // Their names in the file, from the menu of a row, of its group and of the Defaults.
        capture_clipboard();
        const auto group_name = [&](std::string_view key) {
            const kit::rect bounds = record().items()[group_index(key)].bounds;
            return copied_name_at(editor, panel, scope, math::vec2(bounds.min.x + 40.0f, bounds.centre().y));
        };
        CHECK(copied_name_at(editor, panel, scope, on_label(default_row("ssao", "radius"))) ==
          "rendering.defaults.ssao.radius");
        CHECK(group_name("shadows") == "rendering.defaults.shadows");
        CHECK(group_name(project_settings_panel::DEFAULTS_KEY) == "rendering.defaults");
    }

    TEST_CASE("project_settings_panel - apply_render_default sends one snake_case leaf and the live defaults follow") {
        editor_test::headless_editor editor = {};
        project_settings_panel panel = {};
        const renderer::render_settings engineDefaults = {};
        const usize undoBefore = editor.context().undo().size();

        // A number: one leaf, saved, live, undoable.
        CHECK(panel.apply_render_default(
          editor.context(),
          "post_process",
          "bloomIntensity",
          core::json::init_value(0.2).to_document()
        ));
        CHECK(panel.edits_sent() == 1);
        CHECK(panel.last_error().empty());
        CHECK(static_cast<f64>(live_render_defaults(editor).postProcess.bloomIntensity) == doctest::Approx(0.2));
        CHECK(editor.context().undo().size() == undoBefore + 1);
        {
            const core::json::document rendering = rendering_on_disk(editor);
            const core::json::value defaults = rendering.root()["defaults"];
            REQUIRE(defaults.is_object());
            CHECK(defaults.size() == 1);
            CHECK(defaults["post_process"].size() == 1);
            CHECK(defaults["post_process"]["bloom_intensity"].as_f64() == doctest::Approx(0.2));
        }

        // An enumerator as reflection names it is written lower case, beside the first leaf.
        CHECK(panel.apply_render_default(
          editor.context(),
          "post_process",
          "tonemap",
          core::json::init_value("AGX").to_document()
        ));
        CHECK(live_render_defaults(editor).postProcess.tonemap == renderer::tonemap_operator::AGX);
        CHECK(rendering_on_disk(editor).root()["defaults"]["post_process"]["tonemap"].as_string() == "agx");
        CHECK(rendering_on_disk(editor).root()["defaults"]["post_process"].size() == 2);
        CHECK(panel.edits_sent() == 2);

        // Nothing to send: the live value again (an enumerator in any case), or the engine default of a key the file
        // does not have.
        CHECK(panel.apply_render_default(
          editor.context(),
          "post_process",
          "tonemap",
          core::json::init_value("agx").to_document()
        ));
        CHECK(panel.apply_render_default(
          editor.context(),
          "post_process",
          "bloomIntensity",
          core::json::init_value(0.2).to_document()
        ));
        CHECK(panel.apply_render_default(
          editor.context(),
          "ssao",
          "radius",
          core::json::init_value(nullptr).to_document()
        ));
        CHECK(panel.edits_sent() == 2);
        CHECK(editor.context().undo().size() == undoBefore + 2);

        // Undo puts the file and the live defaults back, one edit at a time.
        (void) editor.ok("history.undo");
        CHECK(live_render_defaults(editor).postProcess.tonemap == engineDefaults.postProcess.tonemap);
        CHECK_FALSE(rendering_on_disk(editor).root()["defaults"]["post_process"].contains("tonemap"));
        (void) editor.ok("history.undo");
        CHECK(live_render_defaults(editor) == engineDefaults);
    }

    TEST_CASE("project_settings_panel - apply_render_default refuses what the defaults cannot take and says why") {
        editor_test::headless_editor editor = {};
        project_settings_panel panel = {};
        const renderer::render_settings engineDefaults = {};
        const usize undoBefore = editor.context().undo().size();
        SUBCASE("a value project.set_settings refuses: the error names the row, nothing changes") {
            CHECK_FALSE(panel.apply_render_default(
              editor.context(),
              "ssao",
              "radius",
              core::json::init_value(99.0).to_document()
            ));
            CHECK(panel.edits_sent() == 1);
            CHECK(panel.last_error().starts_with("/rendering/defaults/ssao/radius: "));
            CHECK(panel.last_error().find("INVALID_ARGS") != std::string::npos);
            CHECK(panel.last_error().find("rendering/defaults/ssao/radius") != std::string::npos);
        }
        SUBCASE("a group the settings do not have") {
            CHECK_FALSE(panel.apply_render_default(
              editor.context(),
              "teapot",
              "radius",
              core::json::init_value(1.0).to_document()
            ));
            CHECK(panel.edits_sent() == 0);
            CHECK(panel.last_error() == "rendering.defaults has no field teapot.radius");
        }
        SUBCASE("a field its group does not have, or a snake_case key instead of the field's name") {
            for (const std::string_view field : {"teapot", "bloom_intensity", ""}) {
                CAPTURE(field);
                CHECK_FALSE(panel.apply_render_default(
                  editor.context(),
                  "post_process",
                  field,
                  core::json::init_value(1.0).to_document()
                ));
                CHECK(panel.last_error().starts_with("rendering.defaults has no field post_process."));
            }
            CHECK(panel.edits_sent() == 0);
        }
        SUBCASE("a value of the wrong type") {
            CHECK_FALSE(panel.apply_render_default(
              editor.context(),
              "shadows",
              "enabled",
              core::json::init_value("yes").to_document()
            ));
            CHECK(panel.last_error().starts_with("/rendering/defaults/shadows/enabled: "));
        }
        CHECK(live_render_defaults(editor) == engineDefaults);
        CHECK(editor.context().undo().size() == undoBefore);
        CHECK_FALSE(rendering_on_disk(editor).root().contains("defaults"));
        // The next good edit clears the error.
        CHECK(panel.apply_render_default(
          editor.context(),
          "ssao",
          "enabled",
          core::json::init_value(false).to_document()
        ));
        CHECK(panel.last_error().empty());
    }

    TEST_CASE("project_settings_panel - without published live defaults the rendering section has no Defaults rows "
      "and apply_render_default refuses") {
        editor_test::headless_editor_options options = {};
        options.extraProjectJson = R"("rendering": {"defaults": {"ssao": {"radius": 2}}})";
        editor_test::headless_editor editor(options);
        project_settings_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 4000.0f));
        editor_test::ui_kit uiKit;
        renderer::render_defaults *&published = editor.context().engine_context().renderDefaults;
        REQUIRE(published != nullptr);
        {
            const editor_test::unpublished_defaults unpublished(published);
            frames(editor, panel, scope, 2);
            // As before the rows existed: the file's defaults are a read-only object, and no group is drawn.
            CHECK(has_row("/rendering/defaults"));
            CHECK(field_in("/rendering/defaults") == nullptr);
            CHECK(default_rows_drawn() == 0);
            CHECK(record().find(project_settings_panel::DEFAULTS_KEY) == nullptr);
            CHECK_FALSE(panel.apply_render_default(
              editor.context(),
              "ssao",
              "radius",
              core::json::init_value(3.0).to_document()
            ));
            CHECK(panel.last_error() == "the live rendering defaults are not published");
            CHECK(panel.edits_sent() == 0);
        }
        frames(editor, panel, scope, 2);
        CHECK(default_rows_drawn() == 26);
        CHECK_FALSE(has_row("/rendering/defaults"));
    }

    TEST_CASE("project_settings_panel - a Defaults number sends one edit when committed") {
        editor_test::headless_editor editor = {};
        project_settings_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 4000.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        const usize undoBefore = editor.context().undo().size();
        const auto field_of = [](std::string_view group, std::string_view key) {
            const kit::record_item *field = field_in(default_row(group, key));
            REQUIRE(field != nullptr);
            CHECK(field->kind == kit::widget_kind::NUMBER_FIELD);
            return field->id;
        };
        SUBCASE("a float typed: the file holds the number the field showed") {
            type_into(editor, panel, scope, field_of("post_process", "bloom_intensity"), "0.06");
            CHECK(live_render_defaults(editor).postProcess.bloomIntensity == 0.06f);
            CHECK(panel.edits_sent() == 1);
            CHECK(editor.context().undo().size() == undoBefore + 1);
            CHECK(rendering_on_disk(editor).root()["defaults"]["post_process"]["bloom_intensity"].as_f64() == 0.06);
            CHECK(record().text_of(*field_in(default_row("post_process", "bloom_intensity"))) == "0.06");
        }
        SUBCASE("a whole number typed") {
            type_into(editor, panel, scope, field_of("shadows", "cascade_count"), "2");
            CHECK(live_render_defaults(editor).shadows.cascadeCount == 2);
            CHECK(rendering_on_disk(editor).root()["defaults"]["shadows"]["cascade_count"].as_u64() == 2);
            CHECK(panel.edits_sent() == 1);
        }
        SUBCASE("a number is held inside its range") {
            type_into(editor, panel, scope, field_of("ssao", "radius"), "50");
            const f64 radius = static_cast<f64>(live_render_defaults(editor).ssao.radius);
            CHECK(radius == doctest::Approx(static_cast<f64>(renderer::MAX_SSAO_RADIUS)));
            CHECK(panel.last_error().empty());
        }
        SUBCASE("the value in effect typed again sends nothing") {
            type_into(editor, panel, scope, field_of("ssao", "radius"), "1");
            CHECK(panel.edits_sent() == 0);
            CHECK(editor.context().undo().size() == undoBefore);
        }
        SUBCASE("a drag shows its value live and sends one edit when let go") {
            const f32 radius = live_render_defaults(editor).ssao.radius;
            const kit::rect bounds = field_in(default_row("ssao", "radius"))->bounds;
            const math::vec2 start(bounds.min.x + 20.0f, bounds.centre().y);
            scope.set_mouse(start, false);
            draw_pinned(editor, panel, scope);
            scope.set_mouse(start, true);
            draw_pinned(editor, panel, scope);
            for (int step = 1; step <= 4; ++step) {
                CAPTURE(step);
                scope.set_mouse(start + math::vec2(10.0f * static_cast<f32>(step), 0.0f), true);
                draw_pinned(editor, panel, scope);
            }
            CHECK(panel.edits_sent() == 0);
            CHECK(live_render_defaults(editor).ssao.radius == radius);
            CHECK(record().text_of(*field_in(default_row("ssao", "radius"))) != "1");
            scope.set_mouse(start + math::vec2(40.0f, 0.0f), false);
            frames(editor, panel, scope, 2);
            CHECK(panel.edits_sent() == 1);
            CHECK(live_render_defaults(editor).ssao.radius > radius);
            CHECK(editor.context().undo().size() == undoBefore + 1);
        }
    }

    TEST_CASE("project_settings_panel - Use engine default is offered only for a key in the file and removes it") {
        editor_test::headless_editor editor = {};
        project_settings_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 4000.0f));
        editor_test::ui_kit uiKit;
        const renderer::render_settings engineDefaults = {};
        frames(editor, panel, scope, 2);
        const std::string radius = default_row("ssao", "radius");
        const std::string help = field_help<renderer::ssao_settings>("radius");
        // Resting on the value: the tooltip's whole text. The pointer leaves after.
        const auto hover = [&]() {
            hover_row(editor, panel, scope, radius);
            const std::string seen = tooltip_text();
            scope.set_mouse(math::vec2(-1000.0f, -1000.0f), false);
            frames(editor, panel, scope, 2);
            return seen;
        };
        // No key in the file: the tooltip names the engine's default, and the row's menu offers only the name.
        CHECK(hover() == help + "\nThis is the engine's default: 1.");
        right_click_value(editor, panel, scope, radius);
        CHECK(record().find(project_settings_panel::ENGINE_DEFAULT_ITEM) == nullptr);
        CHECK(record().find(COPY_SETTING_NAME_ITEM) != nullptr);
        close_popups(editor, panel, scope);

        const core::json::document tuned = core::json::init_value(2.5).to_document();
        REQUIRE(panel.apply_render_default(editor.context(), "ssao", "radius", tuned));
        frames(editor, panel, scope, 2);
        // The key in the file: the help alone, as the value shown is the file's.
        CHECK(hover() == help);
        const usize undoBefore = editor.context().undo().size();
        right_click_value(editor, panel, scope, radius);
        const kit::record_item *item = record().find(project_settings_panel::ENGINE_DEFAULT_ITEM);
        REQUIRE(item != nullptr);
        CHECK(item->kind == kit::widget_kind::MENU_ITEM);
        CHECK(record().text_of(*item) == "Use engine default");
        CHECK(record().find(COPY_SETTING_NAME_ITEM) != nullptr);
        // Use engine default: the key leaves the file, the engine's default is live again, one undo entry.
        ImGui::ActivateItemByID(item->id);
        frames(editor, panel, scope, 2);
        CHECK(live_render_defaults(editor).ssao.radius == engineDefaults.ssao.radius);
        CHECK_FALSE(rendering_on_disk(editor).root()["defaults"]["ssao"].contains("radius"));
        CHECK(editor.context().undo().size() == undoBefore + 1);
        CHECK(record().find(project_settings_panel::ENGINE_DEFAULT_ITEM) == nullptr);
        CHECK(record().text_of(*field_in(radius)) == "1");
        // Undone, the tuned value is back.
        (void) editor.ok("history.undo");
        CHECK(static_cast<f64>(live_render_defaults(editor).ssao.radius) == doctest::Approx(2.5));
        // apply_render_default with null is what the item sends; a key the file lacks sends nothing.
        const core::json::document engineDefault = core::json::init_value(nullptr).to_document();
        CHECK(panel.apply_render_default(editor.context(), "ssao", "radius", engineDefault));
        CHECK(live_render_defaults(editor).ssao.radius == engineDefaults.ssao.radius);
        const u32 sent = panel.edits_sent();
        CHECK(panel.apply_render_default(editor.context(), "ssao", "radius", engineDefault));
        CHECK(panel.edits_sent() == sent);
    }

    TEST_CASE("project_settings_panel - a lenient-load problem shows under its row") {
        editor_test::headless_editor_options options = {};
        SUBCASE("a leaf out of range: under its row, until an edit replaces it") {
            options.extraProjectJson = R"("rendering": {"defaults": {"ssao": {"radius": 99}}})";
            editor_test::headless_editor editor(options);
            editor.log().allow_errors();
            project_settings_panel panel = {};
            imgui_frame_scope scope(math::vec2(1280.0f, 4000.0f));
            editor_test::ui_kit uiKit;
            frames(editor, panel, scope, 2);
            const std::string radius = default_row("ssao", "radius");
            const std::vector<kit::record_item> note = note_lines(row_index(radius), kit::colour_token::ERR);
            REQUIRE_FALSE(note.empty());
            CHECK(joined(note).starts_with("/rendering/defaults/ssao/radius: "));
            CHECK(note_lines(row_index(default_row("ssao", "intensity")), kit::colour_token::ERR).empty());
            CHECK(note_lines(group_index("ssao"), kit::colour_token::ERR).empty());
            // The row shows the value in effect, the engine's default.
            CHECK(record().text_of(*field_in(radius)) == "1");
            // A refused edit's error wins on its own row.
            CHECK_FALSE(panel.apply_render_default(
              editor.context(),
              "ssao",
              "radius",
              core::json::init_value(50.0).to_document()
            ));
            frames(editor, panel, scope, 2);
            CHECK(joined(note_lines(row_index(radius), kit::colour_token::ERR)) == panel.last_error());
            // The value in effect is sent all the same over a problem, replacing it: the note goes.
            const core::json::document inEffect = core::json::init_value(1.0).to_document();
            CHECK(panel.apply_render_default(editor.context(), "ssao", "radius", inEffect));
            CHECK(panel.edits_sent() == 2);
            frames(editor, panel, scope, 2);
            CHECK(note_lines(row_index(radius), kit::colour_token::ERR).empty());
            CHECK(rendering_on_disk(editor).root()["defaults"]["ssao"]["radius"].as_f64() == 1.0);
        }
        SUBCASE("a group that is not an object: under the group's header") {
            options.extraProjectJson = R"("rendering": {"defaults": {"ssao": 5}})";
            editor_test::headless_editor editor(options);
            editor.log().allow_errors();
            project_settings_panel panel = {};
            imgui_frame_scope scope(math::vec2(1280.0f, 4000.0f));
            editor_test::ui_kit uiKit;
            frames(editor, panel, scope, 2);
            const std::vector<kit::record_item> note = note_lines(group_index("ssao"), kit::colour_token::ERR);
            REQUIRE_FALSE(note.empty());
            CHECK(joined(note).starts_with("/rendering/defaults/ssao: "));
            CHECK(note.front().bounds.min.y >= record().items()[group_index("ssao")].bounds.max.y);
            CHECK(default_rows_drawn() == 26);
            CHECK(note_lines(group_index(project_settings_panel::DEFAULTS_KEY), kit::colour_token::ERR).empty());
            // The value in effect is sent all the same over a problem of its group, replacing the group: the note goes.
            CHECK(panel.apply_render_default(
              editor.context(),
              "ssao",
              "radius",
              core::json::init_value(1.0).to_document()
            ));
            CHECK(panel.edits_sent() == 1);
            frames(editor, panel, scope, 2);
            CHECK(note_lines(group_index("ssao"), kit::colour_token::ERR).empty());
            CHECK(rendering_on_disk(editor).root()["defaults"]["ssao"].is_object());
        }
        SUBCASE("defaults that are not an object: under the Defaults header") {
            options.extraProjectJson = R"("rendering": {"defaults": 7})";
            editor_test::headless_editor editor(options);
            editor.log().allow_errors();
            project_settings_panel panel = {};
            imgui_frame_scope scope(math::vec2(1280.0f, 4000.0f));
            editor_test::ui_kit uiKit;
            frames(editor, panel, scope, 2);
            const std::vector<kit::record_item> note =
              note_lines(group_index(project_settings_panel::DEFAULTS_KEY), kit::colour_token::ERR);
            REQUIRE_FALSE(note.empty());
            CHECK(joined(note).starts_with("/rendering/defaults: "));
            CHECK_FALSE(has_row("/rendering/defaults"));
            CHECK(default_rows_drawn() == 26);
            // The value in effect is sent all the same over a problem of the defaults, replacing them: the note goes.
            CHECK(panel.apply_render_default(
              editor.context(),
              "ssao",
              "radius",
              core::json::init_value(1.0).to_document()
            ));
            CHECK(panel.edits_sent() == 1);
            frames(editor, panel, scope, 2);
            CHECK(note_lines(group_index(project_settings_panel::DEFAULTS_KEY), kit::colour_token::ERR).empty());
            CHECK(rendering_on_disk(editor).root()["defaults"].is_object());
        }
    }

    TEST_CASE("project_settings_panel - two lenient-load problems are fixed one at a time, each note going with its "
              "fix") {
        // project.set_settings never fails worse (owner Q5 B): a fix goes through while the file's other problem stays.
        editor_test::headless_editor_options options = {};
        options.extraProjectJson = R"("rendering": {"defaults": {"ssao": {"radius": 99}, "shadows": {"distance": 0}}})";
        editor_test::headless_editor editor(options);
        editor.log().allow_errors();
        project_settings_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 4000.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        const std::string radius = default_row("ssao", "radius");
        const std::string distance = default_row("shadows", "distance");
        const auto note_of = [](const std::string &row) {
            return joined(note_lines(row_index(row), kit::colour_token::ERR));
        };
        CHECK(note_of(radius).starts_with("/rendering/defaults/ssao/radius: "));
        CHECK(note_of(distance).starts_with("/rendering/defaults/shadows/distance: "));

        const kit::record_item *radiusField = field_in(radius);
        REQUIRE(radiusField != nullptr);
        type_into(editor, panel, scope, radiusField->id, "2");
        CHECK(panel.edits_sent() == 1);
        CHECK(panel.last_error().empty());
        CHECK(note_of(radius).empty());
        CHECK(note_of(distance).starts_with("/rendering/defaults/shadows/distance: "));
        CHECK(record().text_of(*field_in(radius)) == "2");
        CHECK(live_render_defaults(editor).ssao.radius == 2.0f);

        const kit::record_item *distanceField = field_in(distance);
        REQUIRE(distanceField != nullptr);
        type_into(editor, panel, scope, distanceField->id, "40");
        CHECK(panel.edits_sent() == 2);
        CHECK(panel.last_error().empty());
        CHECK(note_of(radius).empty());
        CHECK(note_of(distance).empty());
        const std::array<std::string_view, 3> headers = {"ssao", "shadows", project_settings_panel::DEFAULTS_KEY};
        for (const std::string_view group : headers) {
            CAPTURE(group);
            CHECK(note_lines(group_index(group), kit::colour_token::ERR).empty());
        }
        CHECK(record().text_of(*field_in(distance)) == "40");
        CHECK(live_render_defaults(editor).shadows.distance == 40.0f);

        // Each undo brings back the note of the problem its fix took away.
        (void) editor.ok("history.undo");
        frames(editor, panel, scope, 2);
        CHECK(note_of(radius).empty());
        CHECK(note_of(distance).starts_with("/rendering/defaults/shadows/distance: "));
        (void) editor.ok("history.undo");
        frames(editor, panel, scope, 2);
        CHECK(note_of(radius).starts_with("/rendering/defaults/ssao/radius: "));
        CHECK(note_of(distance).starts_with("/rendering/defaults/shadows/distance: "));

        // A refused edit's error shows under its own row while the other problem's note stays.
        CHECK_FALSE(panel.apply_render_default(
          editor.context(),
          "ssao",
          "radius",
          core::json::init_value(50.0).to_document()
        ));
        CHECK(panel.edits_sent() == 3);
        CHECK(panel.last_error().find("rendering/defaults/ssao/radius") != std::string::npos);
        frames(editor, panel, scope, 2);
        CHECK(note_of(radius) == panel.last_error());
        CHECK(note_of(distance).starts_with("/rendering/defaults/shadows/distance: "));
        CHECK(rendering_on_disk(editor).root()["defaults"]["ssao"]["radius"].as_i64() == 99);
    }

    TEST_CASE("project_settings_panel - without a renderer the MSAA choice offers Off alone: 2x, 4x and 8x greyed, "
      "never sent, the tooltip says why") {
        // Owner Q1 B: the counts this machine cannot render are greyed. An editor without a renderer renders none but
        // Off (the binding's answer), so the choice that sent 4x here before now offers Off alone.
        editor_test::headless_editor editor = {};
        REQUIRE(editor.context().renderer() == nullptr);
        project_settings_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 4000.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        const std::string msaa = default_row("anti_aliasing", "msaa_sample_count");
        REQUIRE(field_in(msaa) != nullptr);
        CHECK(field_in(msaa)->kind == kit::widget_kind::DROPDOWN);
        CHECK(record().text_of(*field_in(msaa)) == "Off");
        // Opened: every count is listed, all but Off disabled; opening sends nothing.
        ImGui::ActivateItemByID(field_in(msaa)->id);
        frames(editor, panel, scope, 2);
        REQUIRE(list_rows() == std::vector<std::string>{"Off", "2x", "4x", "8x"});
        for (const kit::record_item &row : list_row_items()) {
            const bool off = record().text_of(row) == "Off";
            CAPTURE(record().text_of(row));
            CHECK(row.has(kit::item_state_flags::DISABLED) == !off);
            CHECK((row.text == kit::colour_token::DISABLED_TEXT) == !off);
        }
        // A click on 4x sends nothing and leaves the file and the live default as they were.
        click_at(editor, panel, scope, list_row_items()[2].bounds.centre());
        CHECK(panel.edits_sent() == 0);
        CHECK(live_render_defaults(editor).antiAliasing.msaaSampleCount == 1);
        CHECK_FALSE(rendering_on_disk(editor).root()["defaults"]["anti_aliasing"].contains("msaa_sample_count"));
        CHECK(record().text_of(*field_in(msaa)) == "Off");
        close_popups(editor, panel, scope);
        // The row's tooltip: what the setting does, why counts are greyed, then the engine's default.
        const std::string tooltip = field_help<renderer::anti_aliasing_settings>("msaaSampleCount");
        hover_row(editor, panel, scope, msaa);
        CHECK(label_holds(tooltip + "\n" + std::string(project_settings_panel::MSAA_LIMIT_HINT) + "\n" +
                          "This is the engine's default: Off."));
        scope.set_mouse(math::vec2(-1000.0f, -1000.0f), false);
        frames(editor, panel, scope, 2);
        // No other choice greys anything, and no other row's tooltip says it.
        const std::array<std::string, 2> others = {
          default_row("post_process", "tonemap"),
          default_row("shadows", "default_filter"),
        };
        for (const std::string &other : others) {
            CAPTURE(other);
            REQUIRE(field_in(other) != nullptr);
            ImGui::ActivateItemByID(field_in(other)->id);
            frames(editor, panel, scope, 2);
            const std::vector<kit::record_item> rows = list_row_items();
            CHECK_FALSE(rows.empty());
            for (const kit::record_item &row : rows) {
                CAPTURE(record().text_of(row));
                CHECK_FALSE(row.has(kit::item_state_flags::DISABLED));
            }
            close_popups(editor, panel, scope);
        }
        hover_row(editor, panel, scope, default_row("post_process", "tonemap"));
        CHECK(label_holds(field_help<renderer::post_process_settings>("tonemap")));
        CHECK_FALSE(label_holds(project_settings_panel::MSAA_LIMIT_HINT));
        CHECK(panel.edits_sent() == 0);
    }

    TEST_CASE("project_settings_panel - on a renderer its mask decides which MSAA counts are greyed (none on the null "
      "device) and one choice sends one msaa_sample_count leaf") {
        editor_test::headless_editor editor(editor_test::offscreen_options({}));
        const renderer::renderer *drawing = editor.context().renderer();
        REQUIRE(drawing != nullptr);
        const u32 mask = drawing->supported_msaa_sample_counts();
        CAPTURE(mask);
        // As the scene_project anti-aliasing cases: the path below needs a renderer that has 4x.
        REQUIRE((mask & 4u) != 0);
        if ((mask & 15u) == 15u) {
            // The null device (and most GPUs) renders every count: nothing is greyed here, and the greyed rows and the
            // tooltip's line are the no-renderer cases' to show.
            MESSAGE("this renderer renders every MSAA count: no row is greyed and the tooltip adds no line");
        }
        project_settings_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 4000.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        const std::string msaa = default_row("anti_aliasing", "msaa_sample_count");
        REQUIRE(field_in(msaa) != nullptr);
        CHECK(record().text_of(*field_in(msaa)) == "Off");
        // Opened: a count is disabled exactly when the renderer lacks it; opening sends nothing.
        ImGui::ActivateItemByID(field_in(msaa)->id);
        frames(editor, panel, scope, 2);
        const std::vector<kit::record_item> rows = list_row_items();
        REQUIRE(rows.size() == 4);
        constexpr std::array<u32, 4> COUNTS = {1, 2, 4, 8};
        for (usize index = 0; index < rows.size(); ++index) {
            CAPTURE(COUNTS[index]);
            CHECK(rows[index].has(kit::item_state_flags::DISABLED) == ((mask & COUNTS[index]) == 0));
        }
        CHECK(panel.edits_sent() == 0);
        close_popups(editor, panel, scope);

        const usize undoBefore = editor.context().undo().size();
        choose(editor, panel, scope, msaa, "4x");
        CHECK(panel.edits_sent() == 1);
        CHECK(live_render_defaults(editor).antiAliasing.msaaSampleCount == 4);
        CHECK(editor.context().undo().size() == undoBefore + 1);
        {
            const core::json::document rendering = rendering_on_disk(editor);
            const core::json::value defaults = rendering.root()["defaults"];
            CHECK(defaults.size() == 1);
            CHECK(defaults["anti_aliasing"].size() == 1);
            CHECK(defaults["anti_aliasing"]["msaa_sample_count"].as_u64() == 4);
        }
        CHECK(record().text_of(*field_in(msaa)) == "4x");
        // Undo: back to 1, and the key leaves the file.
        (void) editor.ok("history.undo");
        frames(editor, panel, scope, 2);
        CHECK(live_render_defaults(editor).antiAliasing.msaaSampleCount == 1);
        CHECK_FALSE(rendering_on_disk(editor).root()["defaults"]["anti_aliasing"].contains("msaa_sample_count"));
        CHECK(record().text_of(*field_in(msaa)) == "Off");
        // Choosing the count in effect sends nothing.
        choose(editor, panel, scope, msaa, "Off");
        CHECK(panel.edits_sent() == 1);
        // The tooltip says why counts are greyed only while some are.
        hover_row(editor, panel, scope, msaa);
        CHECK(label_holds(field_help<renderer::anti_aliasing_settings>("msaaSampleCount")));
        CHECK(label_holds(project_settings_panel::MSAA_LIMIT_HINT) == ((mask & 15u) != 15u));
    }

    TEST_CASE("regression - owner Q1 B a count in project.json this machine cannot render still shows as the value, "
      "greyed in its list") {
        // The file is authoritative: an 8x set for stronger GPUs shows as 8x on an editor that cannot render it, its
        // row greyed and never sent again, and it can still go back to the engine default.
        editor_test::headless_editor_options options = {};
        options.extraProjectJson = R"("rendering": {"defaults": {"anti_aliasing": {"msaa_sample_count": 8}}})";
        editor_test::headless_editor editor(options);
        REQUIRE(editor.context().renderer() == nullptr);
        project_settings_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 4000.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        const std::string msaa = default_row("anti_aliasing", "msaa_sample_count");
        REQUIRE(field_in(msaa) != nullptr);
        CHECK(record().text_of(*field_in(msaa)) == "8x");
        CHECK(field_in(msaa)->text == kit::colour_token::STRONG);
        ImGui::ActivateItemByID(field_in(msaa)->id);
        frames(editor, panel, scope, 2);
        const std::vector<kit::record_item> rows = list_row_items();
        REQUIRE(rows.size() == 4);
        REQUIRE(record().text_of(rows[3]) == "8x");
        CHECK(rows[3].has(kit::item_state_flags::DISABLED));
        CHECK(rows[3].text == kit::colour_token::DISABLED_TEXT);
        click_at(editor, panel, scope, rows[3].bounds.centre());
        // A greyed row is never chosen: the list stays open (a chosen row closes it).
        CHECK(ImGui::GetCurrentContext()->OpenPopupStack.Size == 1);
        CHECK(panel.edits_sent() == 0);
        CHECK(rendering_on_disk(editor).root()["defaults"]["anti_aliasing"]["msaa_sample_count"].as_u64() == 8);
        close_popups(editor, panel, scope);
        // Use engine default removes the key: one edit.
        right_click_value(editor, panel, scope, msaa);
        const kit::record_item *item = record().find(project_settings_panel::ENGINE_DEFAULT_ITEM);
        REQUIRE(item != nullptr);
        ImGui::ActivateItemByID(item->id);
        frames(editor, panel, scope, 2);
        CHECK(panel.edits_sent() == 1);
        CHECK_FALSE(rendering_on_disk(editor).root()["defaults"]["anti_aliasing"].contains("msaa_sample_count"));
        CHECK(record().text_of(*field_in(msaa)) == "Off");
    }

    TEST_CASE("project_settings_panel - the default filter never offers Default") {
        editor_test::headless_editor editor = {};
        project_settings_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 4000.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        const std::string filter = default_row("shadows", "default_filter");
        REQUIRE(field_in(filter) != nullptr);
        ImGui::ActivateItemByID(field_in(filter)->id);
        frames(editor, panel, scope, 2);
        // The shadows' own filter cannot be "the shadows' filter": read_render_settings refuses DEFAULT.
        CHECK(list_rows() == std::vector<std::string>{"Hard", "PCF", "PCSS"});
        close_popups(editor, panel, scope);
        choose(editor, panel, scope, filter, "PCSS");
        CHECK(live_render_defaults(editor).shadows.defaultFilter == renderer::shadow_filter::PCSS);
        CHECK(rendering_on_disk(editor).root()["defaults"]["shadows"]["default_filter"].as_string() == "pcss");
        // Sent by a tool, DEFAULT is refused: project.set_settings refuses a problem the edit adds.
        CHECK_FALSE(panel.apply_render_default(
          editor.context(),
          "shadows",
          "defaultFilter",
          core::json::init_value("DEFAULT").to_document()
        ));
        CHECK(live_render_defaults(editor).shadows.defaultFilter == renderer::shadow_filter::PCSS);
    }

    TEST_CASE("project_settings_panel - FXAA subpixel is drawn only while the post filter is FXAA or the file holds "
      "its key") {
        editor_test::headless_editor editor = {};
        project_settings_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 4000.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        const std::string subpixel = default_row("anti_aliasing", "fxaa_subpixel");
        CHECK_FALSE(has_row(subpixel));
        // FXAA chosen through the panel: the row shows, a number in [0, 1].
        choose(editor, panel, scope, default_row("anti_aliasing", "post"), "FXAA");
        CHECK(live_render_defaults(editor).antiAliasing.post == renderer::post_anti_aliasing::FXAA);
        CHECK(rendering_on_disk(editor).root()["defaults"]["anti_aliasing"]["post"].as_string() == "fxaa");
        REQUIRE(has_row(subpixel));
        CHECK(record().text_of(record().items()[row_index(subpixel)]) == "FXAA subpixel");
        CHECK(field_in(subpixel)->kind == kit::widget_kind::NUMBER_FIELD);
        CHECK(record().text_of(*field_in(subpixel)) == "0.75");
        CHECK(default_rows_drawn() == 27);
        // Back to none: hidden again.
        choose(editor, panel, scope, default_row("anti_aliasing", "post"), "None");
        CHECK_FALSE(has_row(subpixel));
        // A key in the file shows it whatever the filter, so it can be reset.
        REQUIRE(panel.apply_render_default(
          editor.context(),
          "anti_aliasing",
          "fxaaSubpixel",
          core::json::init_value(0.5).to_document()
        ));
        frames(editor, panel, scope, 2);
        CHECK(live_render_defaults(editor).antiAliasing.post == renderer::post_anti_aliasing::NONE);
        REQUIRE(has_row(subpixel));
        CHECK(record().text_of(*field_in(subpixel)) == "0.5");
    }

    TEST_CASE("regression - anti-aliasing design 2.5 a project holding the legacy rendering.anti_aliasing shows it "
      "under Defaults and no read-only anti_aliasing row") {
        // A project saved before anti-aliasing joined the defaults holds rendering.anti_aliasing; the project moves it
        // into rendering.defaults, where it was a read-only object row instead of the Defaults rows.
        editor_test::headless_editor_options options = {};
        options.extraProjectJson = R"("rendering": {"anti_aliasing": {"msaa": 4}})";
        editor_test::headless_editor editor(options);
        project_settings_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 4000.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        CHECK_FALSE(has_row("/rendering/anti_aliasing"));
        CHECK_FALSE(has_row("/rendering/defaults"));
        const std::string msaa = default_row("anti_aliasing", "msaa_sample_count");
        REQUIRE(field_in(msaa) != nullptr);
        CHECK(record().text_of(*field_in(msaa)) == "4x");
        CHECK(live_render_defaults(editor).antiAliasing.msaaSampleCount == 4);
        CHECK(default_rows_drawn() == 26);
        // In the file: it can go back to the engine default.
        right_click_value(editor, panel, scope, msaa);
        CHECK(record().find(project_settings_panel::ENGINE_DEFAULT_ITEM) != nullptr);
    }

#else

    TEST_CASE("project_settings_panel - without the renderer apply_render_default refuses and no Defaults rows exist") {
        editor_test::headless_editor editor = {};
        project_settings_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 4000.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        CHECK(record().find(project_settings_panel::DEFAULTS_KEY) == nullptr);
        CHECK(default_rows_drawn() == 0);
        CHECK_FALSE(panel.apply_render_default(
          editor.context(),
          "ssao",
          "radius",
          core::json::init_value(2.0).to_document()
        ));
        CHECK(panel.last_error() == "the renderer is not in this build");
        CHECK(panel.edits_sent() == 0);
    }

#endif

    TEST_CASE("project_settings_panel - apply_render_default without a project refuses") {
        editor_test::headless_editor_options options = {};
        options.withProject = false;
        options.withScene = false;
        editor_test::headless_editor editor(options);
        project_settings_panel panel = {};
        CHECK_FALSE(panel.apply_render_default(
          editor.context(),
          "ssao",
          "radius",
          core::json::init_value(2.0).to_document()
        ));
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        CHECK(panel.last_error() == "no project is open");
#else
        MESSAGE("without the renderer apply_render_default refuses before it reads the project");
        CHECK(panel.last_error() == "the renderer is not in this build");
#endif
        CHECK(panel.edits_sent() == 0);
    }
}
