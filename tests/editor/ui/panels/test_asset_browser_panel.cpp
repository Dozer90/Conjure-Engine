#include "conjure/testing/doctest.h"

#include "conjure/testing/log_capture.h"
#include "conjure/testing/temp_directory.h"

#include "editor_test_support.h"

#include "kit/support/kit_test_support.h"
#include "ui/draw_test_support.h"
#include "ui/panel_test_support.h"

#include "conjure/assets/asset_database.h"
#include "conjure/core/json/document.h"
#include "conjure/core/log.h"
#include "conjure/editor/editor_error.h"
#include "conjure/editor/kit/kit_context.h"
#include "conjure/editor/kit/record.h"
#include "conjure/editor/kit/views.h"
#include "conjure/editor/kit/widget.h"
#include "conjure/editor/theme.h"
#include "conjure/editor/theme_library.h"
#include "conjure/editor/ui/imgui_frame_scope.h"
#include "conjure/editor/ui/panels/asset_browser_panel.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <array>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

// asset_browser_panel.h: the asset database as a kit table (04b 3.16.11 phase 4: a table now), its filter and import
// strip, opening by a double click or Enter, the rows' context menu, the drag out of the table, the confirmation before
// the open scene is deleted, and the enforcement sweep.

using namespace conjure;
using namespace conjure::editor;
using namespace conjure::editor::ui;
using editor_test::TEST_SCENE;
using editor_test::test_scene_file;

namespace {
    std::string uuid_of(editor_test::headless_editor &editor, std::string_view asset) {
        return std::string(editor.ok("asset.info", core::json::object({{"asset", asset}})).root()["uuid"].as_string());
    }

    /// <summary>
    /// update() and one kit frame of the panel in a window pinned at the origin, 900 x 500, on a scope the case keeps:
    /// an open popup lives in the ImGui context, which a scope of its own per frame would throw away.
    /// </summary>
    void draw_frame(imgui_frame_scope &scope, asset_browser_panel &panel, editor_test::headless_editor &editor) {
        panel.update(editor.context());
        scope.begin_frame();
        {
            const editor_test::kit_frame kitFrame(editor.context());
            ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f), ImGuiCond_Always);
            ImGui::SetNextWindowSize(ImVec2(900.0f, 500.0f), ImGuiCond_Always);
            panel.draw(editor.context());
        }
        scope.end_frame();
    }

    void frames(imgui_frame_scope &scope, asset_browser_panel &panel, editor_test::headless_editor &editor, int n) {
        for (int frame = 0; frame < n; ++frame) {
            draw_frame(scope, panel, editor);
        }
    }

    /// <summary>
    /// The text ImGui's clipboard hooks hold in this test's context (capture_clipboard installs them), so a case reads
    /// what it copied and never the system's clipboard.
    /// </summary>
    std::string sClipboard = {};

    void capture_clipboard() {
        sClipboard.clear();
        ImGuiPlatformIO &platform = ImGui::GetPlatformIO();
        platform.Platform_SetClipboardTextFn = [](ImGuiContext *, const char *text) {
            sClipboard = text != nullptr ? text : "";
        };
        platform.Platform_GetClipboardTextFn = [](ImGuiContext *) {
            return sClipboard.c_str();
        };
    }

    [[nodiscard]] const kit::frame_record &record() {
        REQUIRE(kit::current() != nullptr);
        return kit::current()->record();
    }

    [[nodiscard]] std::vector<kit::record_item> items_of(kit::widget_kind kind) {
        std::vector<kit::record_item> found = {};
        for (const kit::record_item &item : record().items()) {
            if (item.kind == kind) {
                found.push_back(item);
            }
        }
        return found;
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
    /// The table row the panel draws the asset whose path ends in 'suffix' in: the primary assets sorted by path, as
    /// the panel lists them without a filter. REQUIREd to be listed.
    /// </summary>
    [[nodiscard]] usize row_of(editor_test::headless_editor &editor, std::string_view suffix) {
        const assets::asset_database *database = editor.context().asset_database();
        REQUIRE(database != nullptr);
        std::vector<std::string> paths = {};
        for (const assets::asset_record &entry : database->records()) {
            if (!entry.is_sub_asset()) {
                paths.push_back(database->asset_path_of(entry.id).value_or(entry.relativePath));
            }
        }
        std::sort(paths.begin(), paths.end());
        const auto found = std::find_if(paths.begin(), paths.end(), [suffix](const std::string &path) {
            return path.ends_with(suffix);
        });
        REQUIRE(found != paths.end());
        return static_cast<usize>(found - paths.begin());
    }

    /// <summary>
    /// A point on a row of the last frame's table, on its Type cell (away from the path's text).
    /// </summary>
    [[nodiscard]] math::vec2 row_point(usize row) {
        const std::vector<kit::record_item> rows = items_of(kit::widget_kind::TABLE_ROW);
        REQUIRE(row < rows.size());
        const kit::rect &bounds = rows[row].bounds;
        return math::vec2(bounds.max.x - 200.0f, bounds.centre().y);
    }

    /// <summary>
    /// A right click at 'point' (down and up where it went down), which opens the context menu of the row there.
    /// </summary>
    void right_click_at(
      editor_test::headless_editor &editor,
      asset_browser_panel &panel,
      imgui_frame_scope &scope,
      const math::vec2 &point
    ) {
        scope.set_mouse(point, false);
        draw_frame(scope, panel, editor);
        ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Right, true);
        draw_frame(scope, panel, editor);
        ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Right, false);
        frames(scope, panel, editor, 2);
    }

    /// <summary>
    /// A right click on a row, on its Type cell, which opens its context menu.
    /// </summary>
    void right_click(
      editor_test::headless_editor &editor,
      asset_browser_panel &panel,
      imgui_frame_scope &scope,
      usize row
    ) {
        right_click_at(editor, panel, scope, row_point(row));
    }

    /// <summary>
    /// The menu items the last frame drew, by their labels.
    /// </summary>
    [[nodiscard]] std::vector<std::string> menu_labels() {
        std::vector<std::string> labels = {};
        for (const kit::record_item &item : items_of(kit::widget_kind::MENU_ITEM)) {
            labels.emplace_back(record().text_of(item));
        }
        return labels;
    }

    /// <summary>
    /// Opens a row's context menu, as a right click on the row does, and presses one of its items the way keyboard
    /// navigation does (an activation by id), drawing the frames that takes. A disabled item ignores it.
    /// </summary>
    void click_asset_menu(
      editor_test::headless_editor &editor,
      asset_browser_panel &panel,
      imgui_frame_scope &scope,
      usize row,
      std::string_view item
    ) {
        right_click(editor, panel, scope, row);
        const kit::record_item *found = record().find(item);
        REQUIRE_MESSAGE(found != nullptr, item);
        ImGui::ActivateItemByID(found->id);
        frames(scope, panel, editor, 2);
    }

    /// <summary>
    /// A left click on a row, then enough frames that the next click is a single one.
    /// </summary>
    void click(editor_test::headless_editor &editor, asset_browser_panel &panel, imgui_frame_scope &scope, usize row) {
        const math::vec2 point = row_point(row);
        scope.set_mouse(point, false);
        draw_frame(scope, panel, editor);
        scope.set_mouse(point, true);
        draw_frame(scope, panel, editor);
        scope.set_mouse(point, false);
        draw_frame(scope, panel, editor);
        frames(scope, panel, editor, 30);
    }

    void double_click(
      editor_test::headless_editor &editor,
      asset_browser_panel &panel,
      imgui_frame_scope &scope,
      usize row
    ) {
        const math::vec2 point = row_point(row);
        scope.set_mouse(point, false);
        draw_frame(scope, panel, editor);
        for (int clickIndex = 0; clickIndex < 2; ++clickIndex) {
            scope.set_mouse(point, true);
            draw_frame(scope, panel, editor);
            scope.set_mouse(point, false);
            draw_frame(scope, panel, editor);
        }
        frames(scope, panel, editor, 30);
    }

    /// <summary>
    /// The widths of the glyphs drawn in 'colour' inside 'area', over every window of the frame: quads of four
    /// vertices of the colour that sample the font atlas (not its white pixel), top edge first.
    /// </summary>
    [[nodiscard]] std::vector<f32> glyph_widths_in(const kit::rect &area, const theme_colour &colour) {
        const ImU32 packed = editor_test::packed_colour(colour);
        const ImVec2 white = ImGui::GetIO().Fonts->TexUvWhitePixel;
        std::vector<f32> widths = {};
        for (const ImGuiWindow *window : ImGui::GetCurrentContext()->Windows) {
            if (window->DrawList == nullptr) {
                continue;
            }
            const ImVector<ImDrawVert> &vertices = window->DrawList->VtxBuffer;
            for (int index = 0; index + 3 < vertices.Size; ++index) {
                bool quad = true;
                for (int corner = 0; corner < 4; ++corner) {
                    const ImDrawVert &vertex = vertices[index + corner];
                    const bool inside = vertex.pos.x >= area.min.x && vertex.pos.x <= area.max.x &&
                      vertex.pos.y >= area.min.y && vertex.pos.y <= area.max.y;
                    const bool glyph = vertex.uv.x != white.x || vertex.uv.y != white.y;
                    quad = quad && vertex.col == packed && inside && glyph;
                }
                if (!quad || vertices[index].pos.y != vertices[index + 1].pos.y) {
                    continue;
                }
                widths.push_back(vertices[index + 1].pos.x - vertices[index].pos.x);
                index += 3;
            }
        }
        return widths;
    }

    /// <summary>
    /// A project with a prefab (prefabs/cell) and the saved test scene: rows for both.
    /// </summary>
    void make_prefab(editor_test::headless_editor &editor) {
        const std::string root = editor.create_entity("Cell");
        (void) editor.ok("prefab.create", core::json::object({{"entity", root}, {"path", "prefabs/cell"}}));
        (void) editor.ok("scene.save");
    }
}

TEST_SUITE("editor/ui/panels/asset_browser_panel") {

    TEST_CASE("asset_browser_panel - constructs open and empty") {
        asset_browser_panel panel = {};
        CHECK(panel.title() == "Assets");
        CHECK(panel.is_open());
        CHECK(panel.rows_drawn() == 0);
        CHECK(panel.selected_path().empty());
        CHECK(panel.filter().empty());
        CHECK_FALSE(panel.has_pending_delete());
        CHECK(panel.pending_delete_path().empty());
    }

    TEST_CASE("asset_browser_panel - draws one row per primary asset, sorted by path, with its type and status") {
        editor_test::headless_editor editor = {};
        (void) editor_test::write_tiny_png(editor.project_directory() / "assets" / "one.png");
        (void) editor.ok("asset.import", core::json::object({{"source", "one.png"}}));
        (void) editor.ok("scene.save");
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        frames(scope, panel, editor, 2);
        CHECK(panel.rows_drawn() == 2);
        const std::vector<kit::record_item> rows = items_of(kit::widget_kind::TABLE_ROW);
        REQUIRE(rows.size() == 2);
        // The path, the type and the status, in that order; one.png sorts before scenes/.
        CHECK(record().text_of(rows[0]).starts_with("assets://one.png"));
        CHECK(record().text_of(rows[1]).starts_with(TEST_SCENE));
        // The type and the status as people read them, never their ids (the v10 images: "conjure.renderer.material").
        CHECK(record().text_of(rows[0]).find("Texture") != std::string_view::npos);
        CHECK(record().text_of(rows[1]).find("Scene") != std::string_view::npos);
        for (const kit::record_item &row : rows) {
            CHECK(record().text_of(row).find("conjure.") == std::string_view::npos);
            CHECK(record().text_of(row).ends_with("OK"));
        }
        // The header: Path, Type and Status (the grips before Type and Status are header items keyed "resize").
        std::vector<kit::record_item> headers = {};
        for (const kit::record_item &item : items_of(kit::widget_kind::TABLE_HEADER)) {
            if (record().key_of(item) != "resize") {
                headers.push_back(item);
            }
        }
        REQUIRE(headers.size() == 3);
        CHECK(record().text_of(headers[0]) == "Path");
        CHECK(record().text_of(headers[1]) == "Type");
        CHECK(record().text_of(headers[2]) == "Status");
    }

    TEST_CASE("asset_browser_panel - lists the assets mount only, never the rows of another mount") {
        editor_test::headless_editor editor = {};
        (void) editor_test::write_tiny_png(editor.project_directory() / "assets" / "one.png");
        (void) editor.ok("asset.import", core::json::object({{"source", "one.png"}}));
        (void) editor.ok("scene.save");
        (void) editor_test::write_tiny_png(editor.project_directory() / "packs" / "extra.png");

        // A mount other than the project's assets, holding a file of its own, as the engine's content is.
        assets::asset_database *database = editor.context().asset_database();
        REQUIRE(database != nullptr);
        CONJURE_REQUIRE_OK(database->add_mount("packs", "packs"));
        CONJURE_REQUIRE_OK(database->scan());
        bool otherRecord = false;
        for (const assets::asset_record &entry : database->records()) {
            otherRecord = otherRecord || database->asset_path_of(entry.id).value_or("").starts_with("packs://");
        }
        REQUIRE(otherRecord);

        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        frames(scope, panel, editor, 2);
        CHECK(panel.rows_drawn() == 2);
        for (const kit::record_item &row : items_of(kit::widget_kind::TABLE_ROW)) {
            CHECK(record().text_of(row).starts_with("assets://"));
            CHECK(record().text_of(row).find("packs://") == std::string_view::npos);
        }
    }

    TEST_CASE("asset_browser_panel - paths are drawn in the code font, the other columns in the UI font") {
        editor_test::headless_editor editor = {};
        testing::temp_directory directory = {};
        (void) editor_test::write_tiny_png(editor.project_directory() / "assets" / "one.png");
        (void) editor.ok("asset.import", core::json::object({{"source", "one.png"}}));
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        uiKit.load_fonts(directory.path() / "fonts");
        frames(scope, panel, editor, 2);
        REQUIRE(panel.rows_drawn() >= 1);
        // The table's rows sit in a child window of the panel's: every window of the panel is looked at.
        const theme_colour text = uiKit.kit().tokens().colour(kit::colour_token::BODY_TEXT);
        std::vector<f32> widths = {};
        for (const ImGuiWindow *window : ImGui::GetCurrentContext()->Windows) {
            if (std::string_view(window->Name).find("Assets") == std::string_view::npos) {
                continue;
            }
            const std::vector<f32> found = editor_test::glyph_widths(window, text);
            widths.insert(widths.end(), found.begin(), found.end());
        }
        CHECK(std::any_of(widths.begin(), widths.end(), [](f32 width) {
            return width > 10.0f;
        }));
        CHECK(std::any_of(widths.begin(), widths.end(), [](f32 width) {
            return width < 8.0f;
        }));
    }

    TEST_CASE("regression - phase4a images-8 the import field's placeholder is a sentence in BODY, its path MONO") {
        // The import field's placeholder was drawn in the code font beside the filter's in the UI font.
        editor_test::headless_editor editor = {};
        testing::temp_directory directory = {};
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        uiKit.load_fonts(directory.path() / "fonts");
        frames(scope, panel, editor, 2);
        const kit::record_item *found = record().find("##" + std::string(asset_browser_panel::IMPORT_FIELD_KEY));
        REQUIRE(found != nullptr);
        const kit::rect area = found->bounds;
        const kit::token_set &tokens = uiKit.kit().tokens();
        // The test fonts tell the roles apart: the UI font's glyphs are under 8 px, the code font's over 10.
        const std::vector<f32> hint = glyph_widths_in(area, tokens.colour(kit::colour_token::FAINT));
        REQUIRE_FALSE(hint.empty());
        CHECK(std::all_of(hint.begin(), hint.end(), [](f32 width) {
            return width < 8.0f;
        }));
        // A typed path is drawn in the code font, and the placeholder goes.
        ImGui::ActivateItemByID(found->id);
        frames(scope, panel, editor, 2);
        ImGui::GetIO().AddInputCharactersUTF8("one.png");
        frames(scope, panel, editor, 2);
        ImGui::ClearActiveID();
        frames(scope, panel, editor, 2);
        const kit::record_item *typed = record().find("##" + std::string(asset_browser_panel::IMPORT_FIELD_KEY));
        REQUIRE(typed != nullptr);
        REQUIRE(record().text_of(*typed) == "one.png");
        const std::vector<f32> path = glyph_widths_in(area, tokens.colour(kit::colour_token::STRONG));
        REQUIRE_FALSE(path.empty());
        CHECK(std::all_of(path.begin(), path.end(), [](f32 width) {
            return width > 10.0f;
        }));
        CHECK(glyph_widths_in(area, tokens.colour(kit::colour_token::FAINT)).empty());
    }

    TEST_CASE("asset_browser_panel - without assets it shows an empty state, and with a filter one that clears it") {
        editor_test::headless_editor_options options = {};
        options.withProject = false;
        options.withScene = false;
        editor_test::headless_editor editor(options);
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        frames(scope, panel, editor, 2);
        CHECK(panel.rows_drawn() == 0);
        // No database at all, or one without assets: an empty state either way, never an empty table.
        const bool noDatabase = record().find(asset_browser_panel::NO_DATABASE_KEY) != nullptr;
        const bool noAssets = record().find(asset_browser_panel::NO_ASSETS_KEY) != nullptr;
        CHECK((noDatabase || noAssets));
        CHECK(record().find(asset_browser_panel::TABLE_KEY) == nullptr);
    }

    TEST_CASE("asset_browser_panel - a filter that matches nothing shows an empty state whose action clears it") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("scene.save");
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        frames(scope, panel, editor, 2);
        REQUIRE(panel.rows_drawn() == 1);
        const kit::record_item *filter = record().find("##" + std::string(asset_browser_panel::FILTER_KEY));
        REQUIRE(filter != nullptr);
        ImGui::ActivateItemByID(filter->id);
        frames(scope, panel, editor, 2);
        ImGui::GetIO().AddInputCharactersUTF8("nothing like it");
        frames(scope, panel, editor, 2);
        ImGui::ClearActiveID();
        frames(scope, panel, editor, 2);
        CHECK(panel.rows_drawn() == 0);
        const kit::record_item *empty = record().find(asset_browser_panel::NO_MATCH_KEY);
        REQUIRE(empty != nullptr);
        CHECK(record().text_of(*empty) == "No assets match the filter");
        ImGui::ActivateItemByID(record().find("action")->id);
        frames(scope, panel, editor, 2);
        CHECK(panel.filter().empty());
        CHECK(panel.rows_drawn() == 1);
    }

    TEST_CASE("asset_browser_panel - the filter narrows the rows as it is typed") {
        editor_test::headless_editor editor = {};
        (void) editor_test::write_tiny_png(editor.project_directory() / "assets" / "one.png");
        (void) editor.ok("asset.import", core::json::object({{"source", "one.png"}}));
        (void) editor.ok("scene.save");
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        frames(scope, panel, editor, 2);
        REQUIRE(panel.rows_drawn() == 2);
        const kit::record_item *filter = record().find("##" + std::string(asset_browser_panel::FILTER_KEY));
        REQUIRE(filter != nullptr);
        CHECK(filter->kind == kit::widget_kind::SEARCH_FIELD);
        ImGui::ActivateItemByID(filter->id);
        frames(scope, panel, editor, 2);
        ImGui::GetIO().AddInputCharactersUTF8("one");
        frames(scope, panel, editor, 2);
        // Before the edit ends: the rows are narrowed already.
        CHECK(panel.filter() == "one");
        CHECK(panel.rows_drawn() == 1);
        CHECK(record().text_of(items_of(kit::widget_kind::TABLE_ROW)[0]).starts_with("assets://one.png"));
    }

    TEST_CASE("regression - code sweep F531 the filter ignores case: \"player\" finds Player.prefab.json") {
        editor_test::headless_editor editor = {};
        const std::string root = editor.create_entity("Player");
        (void) editor.ok("prefab.create", core::json::object({{"entity", root}, {"path", "prefabs/Player"}}));
        // Écran.png, written and imported by its UTF-8 name.
        const std::filesystem::path screen = std::filesystem::path(std::u8string_view(u8"\u00C9cran.png"));
        (void) editor_test::write_tiny_png(editor.project_directory() / "assets" / screen);
        (void) editor.ok("asset.import", core::json::object({{"source", "\xC3\x89" "cran.png"}}));
        (void) editor.ok("scene.save");
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        frames(scope, panel, editor, 2);
        REQUIRE(panel.rows_drawn() == 3);
        const kit::record_item *filter = record().find("##" + std::string(asset_browser_panel::FILTER_KEY));
        REQUIRE(filter != nullptr);
        ImGui::ActivateItemByID(filter->id);
        frames(scope, panel, editor, 2);
        SUBCASE("ASCII letters") {
            ImGui::GetIO().AddInputCharactersUTF8("player");
            frames(scope, panel, editor, 2);
            CHECK(panel.filter() == "player");
            REQUIRE(panel.rows_drawn() == 1);
            CHECK(record().text_of(items_of(kit::widget_kind::TABLE_ROW)[0]).starts_with(
              "assets://prefabs/Player.prefab.json"
            ));
            // Upper case in the filter finds the lower case of the path as well.
            ImGui::GetIO().AddInputCharactersUTF8(".PREFAB");
            frames(scope, panel, editor, 2);
            CHECK(panel.filter() == "player.PREFAB");
            CHECK(panel.rows_drawn() == 1);
        }
        SUBCASE("letters beyond A-Z: \"ecran\" with e acute finds Ecran.png with capital E acute") {
            ImGui::GetIO().AddInputCharactersUTF8("\xC3\xA9" "cran");
            frames(scope, panel, editor, 2);
            CHECK(panel.filter() == "\xC3\xA9" "cran");
            REQUIRE(panel.rows_drawn() == 1);
            CHECK(record().text_of(items_of(kit::widget_kind::TABLE_ROW)[0]).starts_with(
              "assets://\xC3\x89" "cran.png"
            ));
        }
    }

    TEST_CASE("asset_browser_panel - Import is disabled until a path is typed, then Enter or Import imports it") {
        editor_test::headless_editor editor = {};
        (void) editor_test::write_tiny_png(editor.project_directory() / "assets" / "one.png");
        (void) editor_test::write_tiny_png(editor.project_directory() / "assets" / "two.png");
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        frames(scope, panel, editor, 2);
        const kit::record_item *import = record().find(asset_browser_panel::IMPORT_KEY);
        REQUIRE(import != nullptr);
        CHECK(has_flag(import->state, kit::item_state_flags::DISABLED));
        {
            // Pressed while disabled, it sends nothing.
            const testing::log_capture logs;
            ImGui::ActivateItemByID(import->id);
            frames(scope, panel, editor, 2);
            CHECK(logs.count(core::log_level::WARN) == 0);
        }
        const auto type_path = [&](const char *path) {
            const kit::record_item *field = record().find("##" + std::string(asset_browser_panel::IMPORT_FIELD_KEY));
            REQUIRE(field != nullptr);
            ImGui::ActivateItemByID(field->id);
            frames(scope, panel, editor, 2);
            ImGui::GetIO().AddInputCharactersUTF8(path);
            frames(scope, panel, editor, 2);
        };
        // Enter in the field.
        type_path("one.png");
        CHECK_FALSE(has_flag(record().find(asset_browser_panel::IMPORT_KEY)->state, kit::item_state_flags::DISABLED));
        ImGui::GetIO().AddKeyEvent(ImGuiKey_Enter, true);
        draw_frame(scope, panel, editor);
        ImGui::GetIO().AddKeyEvent(ImGuiKey_Enter, false);
        frames(scope, panel, editor, 2);
        CHECK(editor.ok("asset.info", core::json::object({{"asset", "one.png"}})).root()["uuid"].is_string());
        // The field is cleared, and Import disabled again.
        CHECK(has_flag(record().find(asset_browser_panel::IMPORT_KEY)->state, kit::item_state_flags::DISABLED));
        // Import itself.
        type_path("two.png");
        ImGui::ClearActiveID();
        frames(scope, panel, editor, 2);
        ImGui::ActivateItemByID(record().find(asset_browser_panel::IMPORT_KEY)->id);
        frames(scope, panel, editor, 2);
        CHECK(editor.ok("asset.info", core::json::object({{"asset", "two.png"}})).root()["uuid"].is_string());
    }

    TEST_CASE("asset_browser_panel - the import field's \"...\" picks a file into it, which Import then imports") {
        editor_test::headless_editor editor = {};
        const testing::temp_directory outside("pick");
        const std::filesystem::path picked = editor_test::write_tiny_png(outside.path() / "picked one.png");
        // The path as the system's picker hands it over: UTF-8 text.
        const std::u8string pickedUtf8 = picked.u8string();
        const std::string pickedText(pickedUtf8.begin(), pickedUtf8.end());
        const std::filesystem::path assets = editor.project_directory() / "assets";
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        frames(scope, panel, editor, 2);
        // No picker (a headless session's kit has none): "..." is disabled, and typing works as the case above shows.
        const kit::record_item *dots = record().find("pick");
        REQUIRE(dots != nullptr);
        CHECK(has_flag(dots->state, kit::item_state_flags::DISABLED));
        u32 asks = 0;
        bool anyFile = false;
        uiKit.kit().set_picker({.pick = [&](const kit::path_request &request) {
            ++asks;
            anyFile = request.kind == kit::path_kind::OPEN_FILE && request.extensions.empty() && request.folder.empty();
            return std::optional<std::string>(pickedText);
        }});
        frames(scope, panel, editor, 2);
        REQUIRE_FALSE(has_flag(record().find("pick")->state, kit::item_state_flags::DISABLED));
        ImGui::ActivateItemByID(record().find("pick")->id);
        frames(scope, panel, editor, 2);
        CHECK(asks == 1);
        CHECK(anyFile);
        // The pick fills the field and enables Import, and imports nothing by itself.
        const kit::record_item *field = record().find("##" + std::string(asset_browser_panel::IMPORT_FIELD_KEY));
        REQUIRE(field != nullptr);
        CHECK(record().text_of(*field) == pickedText);
        CHECK_FALSE(has_flag(record().find(asset_browser_panel::IMPORT_KEY)->state, kit::item_state_flags::DISABLED));
        CHECK_FALSE(std::filesystem::exists(assets / "picked one.png"));
        // Import imports it as a typed path, and clears the field.
        ImGui::ActivateItemByID(record().find(asset_browser_panel::IMPORT_KEY)->id);
        frames(scope, panel, editor, 2);
        CHECK(std::filesystem::is_regular_file(assets / "picked one.png"));
        CHECK(editor.ok("asset.info", core::json::object({{"asset", "picked one.png"}})).root()["uuid"].is_string());
        CHECK(has_flag(record().find(asset_browser_panel::IMPORT_KEY)->state, kit::item_state_flags::DISABLED));
        CHECK(asks == 1);
    }

    TEST_CASE("asset_browser_panel - a click selects a row, a double click asks for a scene, instantiates a prefab") {
        editor_test::headless_editor editor = {};
        make_prefab(editor);
        (void) editor.ok("scene.save_as", core::json::object({{"path", "scenes/other"}}));
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        frames(scope, panel, editor, 2);
        click(editor, panel, scope, row_of(editor, "scenes/test.scene.json"));
        CHECK(panel.selected_path() == TEST_SCENE);
        CHECK(editor.context().scene_path() == "assets://scenes/other.scene.json");
        // The selected look: everything on the row in accentText.
        CHECK(items_of(kit::widget_kind::TABLE_ROW)[row_of(editor, "scenes/test.scene.json")].text ==
          kit::colour_token::ACCENT_TEXT);
        // A double click asks the workspace to open the scene (behind its unsaved-changes question): the panel sends
        // no scene.open itself.
        CHECK_FALSE(panel.take_open_scene_request().has_value());
        double_click(editor, panel, scope, row_of(editor, "scenes/test.scene.json"));
        CHECK(panel.take_open_scene_request() == std::optional<std::string>(std::string(TEST_SCENE)));
        CHECK_FALSE(panel.take_open_scene_request().has_value());
        CHECK(editor.context().scene_path() == "assets://scenes/other.scene.json");
        // On the prefab: an instance of it in the open scene, one undo step.
        const usize undoSteps = editor.context().undo().size();
        double_click(editor, panel, scope, row_of(editor, "prefabs/cell.prefab.json"));
        CHECK(panel.selected_path().ends_with("prefabs/cell.prefab.json"));
        CHECK(editor.context().undo().size() == undoSteps + 1);
    }

    TEST_CASE("asset_browser_panel - Enter on the row the keyboard is on asks to open its asset") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("scene.save");
        (void) editor.ok("scene.save_as", core::json::object({{"path", "scenes/other"}}));
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        frames(scope, panel, editor, 2);
        click(editor, panel, scope, row_of(editor, "scenes/test.scene.json"));
        REQUIRE(panel.selected_path() == TEST_SCENE);
        REQUIRE(editor.context().scene_path() == "assets://scenes/other.scene.json");
        ImGui::GetIO().AddKeyEvent(ImGuiKey_Enter, true);
        draw_frame(scope, panel, editor);
        ImGui::GetIO().AddKeyEvent(ImGuiKey_Enter, false);
        frames(scope, panel, editor, 2);
        CHECK(panel.take_open_scene_request() == std::optional<std::string>(std::string(TEST_SCENE)));
        CHECK(editor.context().scene_path() == "assets://scenes/other.scene.json");
    }

    TEST_CASE("asset_browser_panel - open_asset asks for scenes and instantiates prefabs, nothing else") {
        editor_test::headless_editor editor = {};
        make_prefab(editor);
        const std::string prefab = uuid_of(editor, "prefabs/cell.prefab.json");
        asset_browser_panel panel = {};
        CHECK(panel.open_asset(editor.context(), TEST_SCENE, uuid_of(editor, TEST_SCENE)));
        CHECK(panel.take_open_scene_request() == std::optional<std::string>(std::string(TEST_SCENE)));
        const usize undoSteps = editor.context().undo().size();
        CHECK(panel.open_asset(editor.context(), "assets://prefabs/cell.prefab.json", prefab));
        CHECK(editor.context().undo().size() == undoSteps + 1);
        CHECK_FALSE(panel.open_asset(editor.context(), "assets://one.png", prefab));
        // Without a scene a prefab has nowhere to go: nothing is sent, so nothing is refused.
        (void) editor.ok("scene.close", core::json::object({{"discard", true}}));
        const testing::log_capture logs;
        CHECK_FALSE(panel.open_asset(editor.context(), "assets://prefabs/cell.prefab.json", prefab));
        CHECK(logs.count(core::log_level::WARN) == 0);
    }

    TEST_CASE("asset_browser_panel - a row's context menu reads in sentence case, its items each one command") {
        editor_test::headless_editor editor = {};
        make_prefab(editor);
        (void) editor.ok("scene.save_as", core::json::object({{"path", "scenes/other"}}));
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        frames(scope, panel, editor, 2);

        // On a scene: Open scene, and the right click selected the row.
        right_click(editor, panel, scope, row_of(editor, "scenes/test.scene.json"));
        CHECK(panel.selected_path() == TEST_SCENE);
        CHECK(menu_labels() == std::vector<std::string>{"Reimport", "Open scene", "Copy UUID", "Delete"});
        // Delete is the error tone's: a destructive action.
        const kit::record_item *remove = record().find(asset_browser_panel::DELETE_ITEM);
        REQUIRE(remove != nullptr);
        CHECK(remove->text == kit::colour_token::ERR);
        ImGui::ActivateItemByID(record().find(asset_browser_panel::OPEN_SCENE_ITEM)->id);
        frames(scope, panel, editor, 2);
        CHECK(panel.take_open_scene_request() == std::optional<std::string>(std::string(TEST_SCENE)));
        CHECK(editor.context().scene_path() == "assets://scenes/other.scene.json");

        // On a prefab: Instantiate instead.
        right_click(editor, panel, scope, row_of(editor, "prefabs/cell.prefab.json"));
        CHECK(menu_labels() == std::vector<std::string>{"Reimport", "Instantiate", "Copy UUID", "Delete"});
        frames(scope, panel, editor, 1);

        // Escape closes the menu.
        ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        ImGui::GetIO().AddKeyEvent(ImGuiKey_Escape, true);
        draw_frame(scope, panel, editor);
        ImGui::GetIO().AddKeyEvent(ImGuiKey_Escape, false);
        frames(scope, panel, editor, 2);
        CHECK(menu_labels().empty());

        // Copy UUID puts the asset's uuid on the clipboard.
        const usize scene = row_of(editor, "scenes/test.scene.json");
        click_asset_menu(editor, panel, scope, scene, asset_browser_panel::COPY_UUID_ITEM);
        CHECK(std::string_view(ImGui::GetClipboardText()) == uuid_of(editor, TEST_SCENE));

        // Reimport, one asset.reimport (it logs no failure).
        const testing::log_capture logs;
        click_asset_menu(editor, panel, scope, scene, asset_browser_panel::REIMPORT_ITEM);
        CHECK(logs.count(core::log_level::WARN) == 0);
    }

    TEST_CASE("regression - phase4a panels-9 a row is not dragged out while no drop target takes an asset") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("scene.save");
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        frames(scope, panel, editor, 2);
        const math::vec2 from = row_point(row_of(editor, "scenes/test.scene.json"));
        scope.set_mouse(from, false);
        draw_frame(scope, panel, editor);
        scope.set_mouse(from, true);
        draw_frame(scope, panel, editor);
        scope.set_mouse(from + math::vec2(0.0f, 40.0f), true);
        frames(scope, panel, editor, 2);
        // A press and a move past the drag threshold start no drag: nothing carries the asset, no path follows the
        // pointer, and the row is still pressed (held), as a row of a table without a drag source is.
        CHECK(ImGui::GetDragDropPayload() == nullptr);
        CHECK_FALSE(kit::dragged_tile().has_value());
        CHECK_FALSE(label_holds(TEST_SCENE));
        scope.set_mouse(from + math::vec2(0.0f, 40.0f), false);
        frames(scope, panel, editor, 2);
        CHECK(ImGui::GetDragDropPayload() == nullptr);
        CHECK(editor.context().scene_path() == TEST_SCENE);
    }

    TEST_CASE("regression - phase4a panels-4 Type and Status widen by their grips, a double click gives it back") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("scene.save");
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        frames(scope, panel, editor, 2);
        // The header's cells (its grips are TABLE_HEADER items too, keyed "resize").
        const auto header_cells = [] {
            std::vector<kit::record_item> cells = {};
            for (const kit::record_item &item : items_of(kit::widget_kind::TABLE_HEADER)) {
                if (record().key_of(item) != "resize") {
                    cells.push_back(item);
                }
            }
            return cells;
        };
        // Two grips: before Type and before Status. Path takes what they leave, so it has none, and Type and Status
        // keep their trailing edges: the boundary each grip drags is its column's leading edge (#327).
        std::vector<kit::record_item> grips = {};
        for (const kit::record_item &item : record().items()) {
            if (record().key_of(item) == "resize") {
                grips.push_back(item);
            }
        }
        REQUIRE(grips.size() == 2);
        std::vector<kit::record_item> headers = header_cells();
        REQUIRE(headers.size() == 3);
        CHECK(headers[1].bounds.width() == doctest::Approx(180.0f));
        CHECK(headers[2].bounds.width() == doctest::Approx(110.0f));
        CHECK(grips[0].bounds.max.x == headers[1].bounds.min.x);
        CHECK(grips[1].bounds.max.x == headers[2].bounds.min.x);
        // Type's grip dragged left 40 px: Type is 40 px wider, Path narrower, and the grip is still under the pointer.
        const math::vec2 from = grips[0].bounds.centre();
        const f32 typeEnd = headers[1].bounds.max.x;
        scope.set_mouse(from, false);
        frames(scope, panel, editor, 2);
        scope.set_mouse(from, true);
        draw_frame(scope, panel, editor);
        scope.set_mouse(from - math::vec2(40.0f, 0.0f), true);
        frames(scope, panel, editor, 2);
        scope.set_mouse(from - math::vec2(40.0f, 0.0f), false);
        frames(scope, panel, editor, 2);
        headers = header_cells();
        CHECK(headers[1].bounds.width() == doctest::Approx(220.0f));
        CHECK(headers[1].bounds.max.x == doctest::Approx(typeEnd));
        // A double click on the grip gives Type its 180 back.
        frames(scope, panel, editor, 30);
        std::vector<kit::record_item> moved = {};
        for (const kit::record_item &item : record().items()) {
            if (record().key_of(item) == "resize") {
                moved.push_back(item);
            }
        }
        REQUIRE(moved.size() == 2);
        CHECK(moved[0].bounds.centre().x == doctest::Approx(from.x - 40.0f));
        const math::vec2 back = moved[0].bounds.centre();
        scope.set_mouse(back, false);
        draw_frame(scope, panel, editor);
        for (int clickIndex = 0; clickIndex < 2; ++clickIndex) {
            scope.set_mouse(back, true);
            draw_frame(scope, panel, editor);
            scope.set_mouse(back, false);
            draw_frame(scope, panel, editor);
        }
        frames(scope, panel, editor, 2);
        CHECK(header_cells()[1].bounds.width() == doctest::Approx(180.0f));
    }

    TEST_CASE("asset_browser_panel - the column grips show a rule at rest, line2 under the pointer too, kept on "
      "reopen") {
        // #327, the owner's failed Inspector check (form 17c): a column's grip shows at rest.
        editor_test::headless_editor editor = {};
        (void) editor.ok("scene.save");
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        const kit::token_set &tokens = uiKit.kit().tokens();
        const std::function<void()> frame = [&] {
            draw_frame(scope, panel, editor);
        };
        frames(scope, panel, editor, 2);
        const auto header = [](bool grips) {
            std::vector<kit::record_item> found = {};
            for (const kit::record_item &item : items_of(kit::widget_kind::TABLE_HEADER)) {
                if ((record().key_of(item) == "resize") == grips) {
                    found.push_back(item);
                }
            }
            return found;
        };
        const std::vector<kit::record_item> grips = header(true);
        REQUIRE(grips.size() == 2);
        // The owner's round 4 look changed this test's header-only rule to one line from the header's top down
        // through the rows (the table's rows' window): "It must be one single line as it moves everything together".
        // His round 5 look changed its faint under the pointer back to line2: "Keep the line using the dark accent
        // colour, I don't like the changing hovered or clicked."
        const theme_colour line2 = tokens.colour(kit::colour_token::LINE2);
        const theme_colour faint = tokens.colour(kit::colour_token::FAINT);
        const theme_colour accent = tokens.colour(kit::colour_token::ACCENT);
        const auto runs = [](const theme_colour &colour, const kit::rect &grip) {
            return editor_test::drawn_runs("Assets/##panel_content", colour, grip.min.x, grip.max.x);
        };
        for (const kit::record_item &grip : grips) {
            const std::vector<kit::rect> rule = runs(line2, grip.bounds);
            REQUIRE(rule.size() == 1);
            CHECK(rule.front().width() == 1.0f);
            CHECK(rule.front().min.y == grip.bounds.min.y);
            CHECK(rule.front().max.y > grip.bounds.max.y);
            CHECK(runs(accent, grip.bounds).empty());
        }
        // Under the pointer the line stays line2; the resize pointer shows it can be dragged.
        const math::vec2 from = grips[1].bounds.centre();
        scope.set_mouse(from, false);
        frames(scope, panel, editor, 2);
        CHECK(ImGui::GetMouseCursor() == ImGuiMouseCursor_ResizeEW);
        CHECK(runs(line2, grips[1].bounds).size() == 1);
        CHECK(runs(faint, grips[1].bounds).empty());
        // Status dragged 30 px wider by its leading edge (the grip follows the pointer, Type keeps its width), then
        // the panel closed and opened again: the width is kept.
        editor_ui_test::drag_with_mouse(from, from - math::vec2(30.0f, 0.0f), frame);
        CHECK(header(false)[2].bounds.width() == doctest::Approx(140.0f));
        CHECK(header(false)[1].bounds.width() == doctest::Approx(180.0f));
        CHECK(header(true)[1].bounds.centre().x == doctest::Approx(from.x - 30.0f));
        panel.set_open(false);
        draw_frame(scope, panel, editor);
        panel.set_open(true);
        frames(scope, panel, editor, 2);
        CHECK(header(false)[2].bounds.width() == doctest::Approx(140.0f));
    }

    TEST_CASE("asset_browser_panel - in the gap before Type or Status a row keeps its menu and its uuid tooltip") {
        // Management's check of the dividers commit: the strip down the rows takes only the left button, so in a
        // divider's gap a right click opens the row's menu and the pointer at rest shows the row's uuid, as anywhere
        // else on the row, while the resize pointer still shows the line can be dragged.
        editor_test::headless_editor editor = {};
        (void) editor.ok("scene.save");
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        capture_clipboard();
        frames(scope, panel, editor, 2);
        const usize scene = row_of(editor, "scenes/test.scene.json");
        const std::string uuid = uuid_of(editor, TEST_SCENE);
        std::vector<kit::record_item> grips = {};
        for (const kit::record_item &item : items_of(kit::widget_kind::TABLE_HEADER)) {
            if (record().key_of(item) == "resize") {
                grips.push_back(item);
            }
        }
        REQUIRE(grips.size() == 2);
        for (usize grip = 0; grip < grips.size(); ++grip) {
            CAPTURE(grip);
            const std::vector<kit::record_item> rows = items_of(kit::widget_kind::TABLE_ROW);
            REQUIRE(scene < rows.size());
            const math::vec2 gap(grips[grip].bounds.centre().x, rows[scene].bounds.centre().y);
            scope.set_mouse(gap, false);
            frames(scope, panel, editor, 40);
            CHECK(ImGui::GetMouseCursor() == ImGuiMouseCursor_ResizeEW);
            CHECK(label_holds(uuid));
            // The row's menu, whose Copy UUID copies that row's uuid.
            sClipboard.clear();
            right_click_at(editor, panel, scope, gap);
            const kit::record_item *copy = record().find(asset_browser_panel::COPY_UUID_ITEM);
            REQUIRE(copy != nullptr);
            ImGui::ActivateItemByID(copy->id);
            frames(scope, panel, editor, 2);
            CHECK(sClipboard == uuid);
            CHECK(menu_labels().empty());
            frames(scope, panel, editor, 30);
        }
    }

    TEST_CASE("asset_browser_panel - request_delete deletes an ordinary asset at once and undo restores it") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("scene.save");
        const std::filesystem::path file = editor_test::write_tiny_png(
          editor.project_directory() / "assets" / "one.png"
        );
        (void) editor.ok("asset.import", core::json::object({{"source", "one.png"}}));
        asset_browser_panel panel = {};
        panel.request_delete(editor.context(), uuid_of(editor, "one.png"), "assets://one.png");
        CHECK_FALSE(panel.has_pending_delete());
        CHECK_FALSE(std::filesystem::exists(file));
        CHECK(editor.context().has_scene());
        (void) editor.ok("history.undo");
        CHECK(std::filesystem::is_regular_file(file));
        // A scene file that is not the open scene is an ordinary asset too.
        (void) editor.ok("scene.save_as", core::json::object({{"path", "scenes/other"}}));
        panel.request_delete(editor.context(), uuid_of(editor, TEST_SCENE), TEST_SCENE);
        CHECK_FALSE(panel.has_pending_delete());
        CHECK_FALSE(std::filesystem::exists(test_scene_file(editor)));
        CHECK(editor.context().scene_path() == "assets://scenes/other.scene.json");
    }

    TEST_CASE("regression - code sweep F656 asset_browser_panel asks for the open scene under another name of its "
      "file") {
        editor_test::headless_editor editor = {};
        (void) editor.create_entity("Kept");
        (void) editor.ok("scene.save");
        const std::string uuid = uuid_of(editor, TEST_SCENE);
        // The scene is open under a name the database does not register for it (a hard link here; on a volume
        // that ignores case, another spelling does the same).
        const std::filesystem::path alias = editor.project_directory() / "assets" / "scenes" / "alias.scene.json";
        std::error_code linkError = {};
        std::filesystem::create_hard_link(test_scene_file(editor), alias, linkError);
        if (linkError) {
            MESSAGE("the volume refused a hard link (" << linkError.message() << "): the alias half is skipped");
            return;
        }
        (void) editor.ok("scene.open", core::json::object({{"path", "scenes/alias"}}));
        REQUIRE(editor.context().scene_path() == "assets://scenes/alias.scene.json");

        asset_browser_panel panel = {};
        panel.request_delete(editor.context(), uuid, TEST_SCENE);
        // The question is raised exactly where the command would refuse: nothing was deleted behind the dialog.
        CHECK(panel.has_pending_delete());
        CHECK(std::filesystem::is_regular_file(test_scene_file(editor)));
        CHECK(editor.context().has_scene());
        CHECK(editor.fail("asset.delete", core::json::object({{"asset", uuid}})) == protocol_error_code::INVALID_ARGS);
    }

    TEST_CASE("regression - code sweep F656 asset_browser_panel asks before deleting the open scene") {
        editor_test::headless_editor editor = {};
        (void) editor.create_entity("Kept");
        (void) editor.ok("scene.save");
        const std::string uuid = uuid_of(editor, TEST_SCENE);
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;

        // The Delete action only raises the question: nothing is closed and nothing is deleted.
        panel.request_delete(editor.context(), uuid, TEST_SCENE);
        REQUIRE(panel.has_pending_delete());
        CHECK(panel.pending_delete_path() == TEST_SCENE);
        CHECK(std::filesystem::is_regular_file(test_scene_file(editor)));
        CHECK(editor.context().has_scene());
        // Drawing shows the dialog and waits; it answers nothing on its own.
        frames(scope, panel, editor, 2);
        CHECK(panel.has_pending_delete());
        CHECK(std::filesystem::is_regular_file(test_scene_file(editor)));

        // Cancel keeps the scene and its file.
        panel.cancel_pending_delete();
        CHECK_FALSE(panel.has_pending_delete());
        CHECK(panel.pending_delete_path().empty());
        draw_frame(scope, panel, editor);
        CHECK(std::filesystem::is_regular_file(test_scene_file(editor)));
        CHECK(editor.context().scene_path() == TEST_SCENE);
        (void) editor.ok("entity.get", core::json::object({{"entity", "Kept"}}));

        // "Close and delete" deletes the file and closes the scene; undo brings the file back.
        (void) editor.create_entity("Unsaved");
        panel.request_delete(editor.context(), uuid, TEST_SCENE);
        REQUIRE(panel.has_pending_delete());
        draw_frame(scope, panel, editor);
        panel.confirm_pending_delete(editor.context());
        CHECK_FALSE(panel.has_pending_delete());
        CHECK_FALSE(std::filesystem::exists(test_scene_file(editor)));
        CHECK_FALSE(editor.context().has_scene());
        draw_frame(scope, panel, editor);
        (void) editor.ok("history.undo");
        CHECK(std::filesystem::is_regular_file(test_scene_file(editor)));
        CHECK(uuid_of(editor, TEST_SCENE) == uuid);
    }

    TEST_CASE("asset_browser_panel - the delete dialog reads in sentence case and its buttons answer it") {
        editor_test::headless_editor editor = {};
        (void) editor.create_entity("Kept");
        (void) editor.ok("scene.save");
        const std::string uuid = uuid_of(editor, TEST_SCENE);
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        frames(scope, panel, editor, 2);
        // The row's Delete raises it.
        (void) editor.create_entity("Unsaved");
        const usize scene = row_of(editor, "scenes/test.scene.json");
        click_asset_menu(editor, panel, scope, scene, asset_browser_panel::DELETE_ITEM);
        REQUIRE(panel.has_pending_delete());
        frames(scope, panel, editor, 2);
        const kit::record_item *dialog = record().find(asset_browser_panel::DELETE_DIALOG_KEY);
        REQUIRE(dialog != nullptr);
        CHECK(dialog->kind == kit::widget_kind::DIALOG);
        CHECK(record().text_of(*dialog) == "Delete open scene");
        CHECK(label_holds("This is the open scene. Deleting it closes the scene."));
        CHECK(label_holds("The scene has unsaved changes, which will be lost."));
        const kit::record_item *confirm = record().find("confirm");
        REQUIRE(confirm != nullptr);
        CHECK(record().text_of(*confirm) == "Close and delete");
        const kit::record_item *cancel = record().find("cancel");
        REQUIRE(cancel != nullptr);
        CHECK(record().text_of(*cancel) == "Cancel");

        SUBCASE("regression - phase4a panels-8 Enter deletes nothing: only a press of Close and delete does") {
            ImGui::GetIO().AddKeyEvent(ImGuiKey_Enter, true);
            draw_frame(scope, panel, editor);
            ImGui::GetIO().AddKeyEvent(ImGuiKey_Enter, false);
            frames(scope, panel, editor, 3);
            CHECK(panel.has_pending_delete());
            CHECK(record().find(asset_browser_panel::DELETE_DIALOG_KEY) != nullptr);
            CHECK(editor.context().has_scene());
            CHECK(std::filesystem::is_regular_file(test_scene_file(editor)));
        }
        SUBCASE("Cancel keeps the scene") {
            ImGui::ActivateItemByID(cancel->id);
            frames(scope, panel, editor, 3);
            CHECK_FALSE(panel.has_pending_delete());
            CHECK(record().find(asset_browser_panel::DELETE_DIALOG_KEY) == nullptr);
            CHECK(editor.context().has_scene());
            CHECK(std::filesystem::is_regular_file(test_scene_file(editor)));
        }
        SUBCASE("Close and delete deletes the file and closes the scene") {
            ImGui::ActivateItemByID(confirm->id);
            frames(scope, panel, editor, 3);
            CHECK_FALSE(panel.has_pending_delete());
            CHECK_FALSE(editor.context().has_scene());
            CHECK_FALSE(std::filesystem::exists(test_scene_file(editor)));
            CHECK(record().find(asset_browser_panel::DELETE_DIALOG_KEY) == nullptr);
        }
        SUBCASE("while playing, Close and delete is disabled and the dialog says why") {
            (void) editor.ok("play.start");
            frames(scope, panel, editor, 2);
            CHECK(label_holds("Stop playing before deleting the open scene."));
            const testing::log_capture logs;
            ImGui::ActivateItemByID(record().find("confirm")->id);
            frames(scope, panel, editor, 3);
            CHECK(panel.has_pending_delete());
            CHECK(editor.context().has_scene());
            CHECK(logs.count(core::log_level::WARN) == 0);
            (void) editor.ok("play.stop");
            frames(scope, panel, editor, 2);
            CHECK_FALSE(label_holds("Stop playing before deleting the open scene."));
        }
        (void) uuid;
    }

    TEST_CASE("regression - code sweep F656 asset_browser_panel keeps the question up while playing instead of "
      "sending a delete the command refuses") {
        editor_test::headless_editor editor = {};
        (void) editor.create_entity("Kept");
        (void) editor.ok("scene.save");
        const std::string uuid = uuid_of(editor, TEST_SCENE);
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        (void) editor.ok("play.start");
        panel.request_delete(editor.context(), uuid, TEST_SCENE);
        REQUIRE(panel.has_pending_delete());
        draw_frame(scope, panel, editor);
        // asset.delete {closeOpenScene} answers WRONG_PLAY_STATE while playing: the confirmation sends nothing,
        // and the question is still there once play has stopped.
        panel.confirm_pending_delete(editor.context());
        draw_frame(scope, panel, editor);
        CHECK(panel.has_pending_delete());
        CHECK(std::filesystem::is_regular_file(test_scene_file(editor)));
        CHECK(editor.context().has_scene());
        CHECK_FALSE(editor.log().contains("asset.delete failed"));
        (void) editor.ok("play.pause");
        panel.confirm_pending_delete(editor.context());
        CHECK(panel.has_pending_delete());
        CHECK_FALSE(editor.log().contains("asset.delete failed"));

        (void) editor.ok("play.stop");
        draw_frame(scope, panel, editor);
        REQUIRE(panel.has_pending_delete());
        panel.confirm_pending_delete(editor.context());
        CHECK_FALSE(panel.has_pending_delete());
        CHECK_FALSE(std::filesystem::exists(test_scene_file(editor)));
        CHECK_FALSE(editor.context().has_scene());
    }

    TEST_CASE("asset_browser_panel - a pending delete is dropped when its scene is no longer the open one") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("scene.save");
        const std::string uuid = uuid_of(editor, TEST_SCENE);
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        panel.request_delete(editor.context(), uuid, TEST_SCENE);
        REQUIRE(panel.has_pending_delete());
        draw_frame(scope, panel, editor);
        // The scene is closed from elsewhere while the dialog is up: the question no longer applies, and the
        // old confirmation must not turn into a delete of a file nobody was asked about.
        (void) editor.ok("scene.close");
        draw_frame(scope, panel, editor);
        CHECK_FALSE(panel.has_pending_delete());
        CHECK(std::filesystem::is_regular_file(test_scene_file(editor)));
        // Confirming with nothing pending does nothing.
        panel.confirm_pending_delete(editor.context());
        CHECK(std::filesystem::is_regular_file(test_scene_file(editor)));
        CHECK(editor.context().undo().size() == 0);
    }

    TEST_CASE("regression - a disabled Instantiate never acts, even when activated by id") {
        // ImGui presses a disabled menu item on an activation by id (a navigation cursor left on it when it became
        // disabled): with no scene to instantiate into, prefab.instantiate was sent and refused with a WARN.
        editor_test::headless_editor editor = {};
        make_prefab(editor);
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        frames(scope, panel, editor, 2);
        // With a scene the activation reaches Instantiate: the prefab is instantiated.
        u64 revision = editor.context().revision();
        const usize undoSteps = editor.context().undo().size();
        click_asset_menu(editor, panel, scope, row_of(editor, "prefabs/cell.prefab.json"), "instantiate");
        CHECK(editor.context().revision() != revision);
        CHECK(editor.context().undo().size() == undoSteps + 1);

        (void) editor.ok("scene.close", core::json::object({{"discard", true}}));
        REQUIRE_FALSE(editor.context().has_scene());
        frames(scope, panel, editor, 2);
        revision = editor.context().revision();
        {
            const testing::log_capture logs;
            click_asset_menu(editor, panel, scope, row_of(editor, "prefabs/cell.prefab.json"), "instantiate");
            CHECK(logs.count(core::log_level::WARN) == 0);
        }
        CHECK(editor.context().revision() == revision);
        CHECK_FALSE(editor.context().has_scene());
    }

    TEST_CASE("asset_browser_panel - the strip and the table run across the panel from edge to edge") {
        editor_test::headless_editor editor = {};
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        frames(scope, panel, editor, 2);
        const ImGuiWindow *content = editor_test::find_window_containing("Assets/##panel_content");
        REQUIRE(content != nullptr);
        REQUIRE(content->ParentWindow != nullptr);
        CHECK(content->Pos.x - content->ParentWindow->InnerRect.Min.x == doctest::Approx(0.0f));
    }

    TEST_CASE("asset_browser_panel - zero canary vertices and zero stock items in every built-in theme at 100 and 150 "
      "% [kit_conformance]") {
        editor_test::headless_editor editor = {};
        make_prefab(editor);
        (void) editor_test::write_tiny_png(editor.project_directory() / "assets" / "one.png");
        (void) editor.ok("asset.import", core::json::object({{"source", "one.png"}}));
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        frames(scope, panel, editor, 2);
        click(editor, panel, scope, row_of(editor, "one.png"));
        kit_test::kit_probe_scope probe;
        const auto sweep = [&](std::string_view what) {
            for (const std::string_view name : kit_test::builtin_theme_names()) {
                editor.context().user_settings().activeTheme = std::string(name);
                editor.context().sync_themes();
                REQUIRE(editor.context().themes().active().name == name);
                for (const f32 scale : {1.0f, 1.5f}) {
                    CAPTURE(what);
                    CAPTURE(name);
                    CAPTURE(scale);
                    uiKit.kit().apply_theme(editor.context().themes().active(), scale);
                    draw_frame(scope, panel, editor);
                    probe.reset();
                    draw_frame(scope, panel, editor);
                    CHECK(kit_test::canary_vertices() == 0);
                    CHECK(probe.stock_items() == 0);
                    CHECK(probe.stock_labels().empty());
                    CHECK(probe.kit_items() > 0);
                    CHECK(uiKit.kit().canary_warnings() == 0);
                }
            }
        };
        sweep("the table");
        // A row's context menu open over it.
        right_click(editor, panel, scope, row_of(editor, "prefabs/cell.prefab.json"));
        REQUIRE_FALSE(menu_labels().empty());
        sweep("the context menu");
        // The delete dialog up.
        ImGui::ClosePopupsExceptModals();
        frames(scope, panel, editor, 2);
        panel.request_delete(editor.context(), uuid_of(editor, TEST_SCENE), TEST_SCENE);
        frames(scope, panel, editor, 2);
        REQUIRE(record().find(asset_browser_panel::DELETE_DIALOG_KEY) != nullptr);
        sweep("the delete dialog");
    }
}
