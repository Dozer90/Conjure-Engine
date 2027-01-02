#include "conjure/testing/doctest.h"

#include "conjure/testing/allocation_scope.h"
#include "conjure/testing/approx.h"
#include "conjure/testing/folder_link.h"
#include "conjure/testing/log_capture.h"
#include "conjure/testing/temp_directory.h"

#include "editor_test_support.h"

#include "kit/support/kit_test_support.h"
#include "kit/text/bundled_font_support.h"
#include "ui/draw_test_support.h"
#include "ui/panel_test_support.h"

#include "editor/core/prefab_view.h"
#include "editor/kit/edit_session.h"
#include "editor/kit/typography.h"
#include "editor/ui/panels/asset_tile.h"

#include "conjure/assets/asset_database.h"
#include "conjure/assets/asset_manager.h"
#include "conjure/assets/asset_meta.h"
#include "conjure/assets/asset_type_registry.h"
#include "conjure/assets/asset_types.h"
#include "conjure/core/jobs/job_system.h"
#include "conjure/core/json/document.h"
#include "conjure/core/json/value.h"
#include "conjure/core/log.h"
#include "conjure/core/math.h"
#include "conjure/core/native_path.h"
#include "conjure/core/platform_detect.h"
#include "conjure/core/string_utils.h"
#include "conjure/core/uuid.h"
#include "conjure/core/vfs/file_system.h"
#include "conjure/editor/background_imports.h"
#include "conjure/editor/command_dispatcher.h"
#include "conjure/editor/editor_camera.h"
#include "conjure/editor/editor_context.h"
#include "conjure/editor/editor_error.h"
#include "conjure/editor/kit/icons.h"
#include "conjure/editor/kit/kit_context.h"
#include "conjure/editor/kit/record.h"
#include "conjure/editor/kit/views.h"
#include "conjure/editor/kit/widget.h"
#include "conjure/editor/play_controller.h"
#include "conjure/editor/selection_set.h"
#include "conjure/editor/theme.h"
#include "conjure/editor/theme_library.h"
#include "conjure/editor/ui/imgui_frame_scope.h"
#include "conjure/editor/ui/panels/asset_browser_panel.h"
#include "conjure/editor/ui/panels/hierarchy_panel.h"
#include "conjure/editor/ui/panels/viewport_panel.h"
#include "conjure/editor/undo_stack.h"
#include "conjure/editor/user_settings.h"
#include "conjure/engine/project.h"
#include "conjure/scene/components.h"
#include "conjure/scene/hierarchy.h"
#include "conjure/scene/register.h"
#include "conjure/scene/scene.h"
#include "conjure/scene/scene_serializer.h"
#include "conjure/ui/register.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <vector>

// asset_browser_panel.h: the asset database as a kit table (04b 3.16.11 phase 4: a table now), its filter and import
// strip, opening by a double click or Enter, the rows' context menu, the drag out of the table, the confirmation before
// the open scene is deleted, files and folders dropped from the system, the rows kept between draws until the records,
// the asset types or the filter change (F530), and the enforcement sweep.

using namespace conjure;
using namespace conjure::editor;
using namespace conjure::editor::ui;
using editor_test::TEST_SCENE;
using editor_test::test_scene_file;

namespace {
    /// <summary>
    /// A document the UI module's importer (conjure::ui::UI_DOCUMENT_IMPORTER_ID) takes: tests/ui/test_providers.cpp's
    /// blank one.
    /// </summary>
    constexpr std::string_view BLANK_UI_DOCUMENT =
      R"({"format": "conjure.ui", "version": 1, "kind": "SCREEN", "nextNodeId": 3,
            "nextMemberId": 1, "contract": {"name": "Blank", "properties": [], "events": []},
            "root": {"id": 1, "type": "panel", "name": "Root", "children": [
              {"id": 2, "type": "image", "name": "Fit", "layout": {"pivot": [0, 0],
               "x": {"anchor": 0, "position": 10}, "y": {"anchor": 0, "position": 20}}}]},
            "bindings": [], "routes": []})";

    std::string uuid_of(editor_test::headless_editor &editor, std::string_view asset) {
        return std::string(editor.ok("asset.info", core::json::object({{"asset", asset}})).root()["uuid"].as_string());
    }

    /// <summary>
    /// A path as the platform hands a dropped one over: UTF-8 text.
    /// </summary>
    std::string dropped_path(const std::filesystem::path &path) {
        const std::u8string text = path.u8string();
        return std::string(text.begin(), text.end());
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

    /// <summary>
    /// True once the panel lists the folders on the disk, which a job lists: the fixture's project has assets/prefabs,
    /// with no asset in it unless the case made one. It looks at the project that is open now, which need not be that
    /// one: without such a folder there is no row to wait for. True as well where the panel draws no tree.
    /// </summary>
    [[nodiscard]] bool lists_disk_folders(editor_test::headless_editor &editor) {
        const engine::project *project = editor.context().project();
        if (kit::current() == nullptr || project == nullptr ||
            !std::filesystem::exists(core::native_path(project->assets_directory() / "prefabs"))) {
            return true;
        }
        const kit::frame_record &drawn = kit::current()->record();
        bool tree = drawn.find(asset_browser_panel::NO_ASSETS_KEY) != nullptr;
        for (const kit::record_item &item : drawn.items()) {
            if (item.kind == kit::widget_kind::TREE_ROW) {
                tree = true;
                // Its text goes on with its badge, such as "Cut".
                const std::string_view text = drawn.text_of(item);
                if (text == "prefabs" || text.starts_with("prefabs ")) {
                    return true;
                }
            }
        }
        return !tree;
    }

    /// <summary>
    /// Draws 'n' frames, and more until the panel lists the folders on the disk, so no row appears later in the case.
    /// </summary>
    void frames(imgui_frame_scope &scope, asset_browser_panel &panel, editor_test::headless_editor &editor, int n) {
        for (int frame = 0; frame < n; ++frame) {
            draw_frame(scope, panel, editor);
        }
        if (!lists_disk_folders(editor)) {
            REQUIRE(editor_test::step_until([&] {
                draw_frame(scope, panel, editor);
            }, [&] {
                return lists_disk_folders(editor);
            }));
        }
    }

    /// <summary>
    /// The text ImGui's clipboard hooks hold in this test's context (capture_clipboard installs them), so a case reads
    /// what it copied and never the system's clipboard.
    /// </summary>
    std::string sClipboard = {};
    constexpr auto REVEAL_LABEL = CONJURE_PLATFORM_WINDOWS ? "Open in Explorer" : "Show in folder";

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
    /// The title of the question that is up, "" without one.
    /// </summary>
    [[nodiscard]] std::string asked() {
        const std::vector<kit::record_item> dialogs = items_of(kit::widget_kind::DIALOG);
        return dialogs.empty() ? std::string() : std::string(record().text_of(dialogs.front()));
    }

    /// <summary>
    /// The line of the question that is up which says exactly this; nullptr without one.
    /// </summary>
    [[nodiscard]] const kit::record_item *line_of(std::string_view text) {
        bool within = false;
        for (const kit::record_item &item : record().items()) {
            within = within || item.kind == kit::widget_kind::DIALOG;
            if (within && item.kind == kit::widget_kind::LABEL && record().text_of(item) == text) {
                return &item;
            }
        }
        return nullptr;
    }

    [[nodiscard]] bool says(std::string_view text) {
        return line_of(text) != nullptr;
    }

    /// <summary>
    /// What Delete says about the open test scene once its file is gone.
    /// </summary>
    constexpr std::string_view ONLY_COPY =
      "The file of test is gone, so the open scene is the only copy left. Save writes the file back.";

    /// <summary>
    /// What the question's button with this key says, "" without one.
    /// </summary>
    [[nodiscard]] std::string button_text(std::string_view key) {
        const kit::record_item *found = record().find(key);
        return found == nullptr ? std::string() : std::string(record().text_of(*found));
    }

    /// <summary>
    /// Runs frames until the panel's drop import ended (the frame task ticks in each).
    /// </summary>
    void finish_import(editor_test::headless_editor &editor, const asset_browser_panel &panel) {
        REQUIRE(editor_test::pump_until(editor, [&] {
            return !panel.importing();
        }));
    }

    /// <summary>
    /// 'count' one-byte text files, the first half in first/, the rest in second/ (file000.txt, file001.txt, ...).
    /// </summary>
    void write_text_files(const testing::temp_directory &outside, usize count) {
        for (usize index = 0; index < count; ++index) {
            const std::string_view folder = index < count / 2 ? "first" : "second";
            REQUIRE(outside.write_text(std::format("{}/file{:03}.txt", folder, index), "x").has_value());
        }
    }

    /// <summary>
    /// A glTF whose buffer is the file scene.bin beside it: three u16 indices, then three POSITION vectors.
    /// </summary>
    constexpr std::string_view EXTERNAL_TRIANGLE_GLTF = R"({
  "asset": {"version": "2.0"},
  "scene": 0,
  "scenes": [{"nodes": [0]}],
  "nodes": [{"mesh": 0, "name": "triangle"}],
  "meshes": [{"primitives": [{"attributes": {"POSITION": 1}, "indices": 0}]}],
  "buffers": [{"uri": "scene.bin", "byteLength": 44}],
  "bufferViews": [
    {"buffer": 0, "byteOffset": 0, "byteLength": 6, "target": 34963},
    {"buffer": 0, "byteOffset": 8, "byteLength": 36, "target": 34962}
  ],
  "accessors": [
    {"bufferView": 0, "componentType": 5123, "count": 3, "type": "SCALAR", "max": [2], "min": [0]},
    {"bufferView": 1, "componentType": 5126, "count": 3, "type": "VEC3", "max": [1, 1, 0], "min": [0, 0, 0]}
  ]
})";

    /// <summary>
    /// The 44 bytes of EXTERNAL_TRIANGLE_GLTF's scene.bin: indices 0, 1, 2 and two bytes of padding, then the
    /// positions (0, 0, 0), (1, 0, 0) and (0, 1, 0).
    /// </summary>
    [[nodiscard]] std::vector<std::byte> triangle_buffer() {
        std::vector<std::byte> bytes(44, std::byte{0});
        bytes[2] = std::byte{1};
        bytes[4] = std::byte{2};
        // 1.0f, little-endian: 00 00 80 3F, as the second vector's x and the third's y.
        for (const usize offset : {usize{8 + 12}, usize{8 + 24 + 4}}) {
            bytes[offset + 2] = std::byte{0x80};
            bytes[offset + 3] = std::byte{0x3F};
        }
        return bytes;
    }

    /// <summary>
    /// Writes 'bytes' to 'path', making its folders; whether it was written.
    /// </summary>
    [[nodiscard]] bool write_bytes(const std::filesystem::path &path, const std::vector<std::byte> &bytes) {
        std::error_code error = {};
        std::filesystem::create_directories(path.parent_path(), error);
        std::ofstream output(path, std::ios::binary);
        output.write(reinterpret_cast<const char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        return output.good();
    }

    /// <summary>
    /// The label of the progress bar the last frame drew, "" without one.
    /// </summary>
    [[nodiscard]] std::string progress_label() {
        bool bar = false;
        for (const kit::record_item &item : record().items()) {
            if (bar && item.kind == kit::widget_kind::LABEL) {
                return std::string(record().text_of(item));
            }
            bar = item.kind == kit::widget_kind::PROGRESS;
        }
        return "";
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

    void double_click_at(
      editor_test::headless_editor &editor,
      asset_browser_panel &panel,
      imgui_frame_scope &scope,
      const math::vec2 &point
    ) {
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

    void double_click(
      editor_test::headless_editor &editor,
      asset_browser_panel &panel,
      imgui_frame_scope &scope,
      usize row
    ) {
        double_click_at(editor, panel, scope, row_point(row));
    }

    /// <summary>
    /// The names in the last frame's folder tree, top to bottom.
    /// </summary>
    [[nodiscard]] std::vector<std::string> tree_names() {
        std::vector<std::string> names = {};
        for (const kit::record_item &item : items_of(kit::widget_kind::TREE_ROW)) {
            names.emplace_back(record().text_of(item));
        }
        return names;
    }

    /// <summary>
    /// Draws until the tree lists 'names' (the folders on the disk are listed by a job, once a second); whether it did.
    /// </summary>
    [[nodiscard]] bool tree_comes_to(
      editor_test::headless_editor &editor,
      asset_browser_panel &panel,
      imgui_frame_scope &scope,
      const std::vector<std::string> &names
    ) {
        return editor_test::step_until([&] {
            draw_frame(scope, panel, editor);
        }, [&] {
            return tree_names() == names;
        });
    }

    /// <summary>
    /// Holds every worker of the editor's job system until it goes, so no job (the listing of the disk's folders) runs
    /// meanwhile and an allocation counted is the draw's own. REQUIREs that each was caught.
    /// </summary>
    class held_workers {
        private:
            core::jobs::job_system *mJobs = nullptr;
            std::atomic<bool> mOpen = false;
            std::atomic<u32> mEntered = 0;
            std::vector<core::jobs::job_handle> mHandles = {};

        public:
            explicit held_workers(editor_test::headless_editor &editor) :
                mJobs(editor.context().engine_context().jobs) {
                REQUIRE(mJobs != nullptr);
                const u32 workers = mJobs->worker_count();
                REQUIRE(workers > 0);
                for (u32 index = 0; index < workers; ++index) {
                    mHandles.push_back(mJobs->schedule([this] {
                        mEntered.fetch_add(1, std::memory_order_acq_rel);
                        while (!mOpen.load(std::memory_order_acquire)) {
                            std::this_thread::yield();
                        }
                    }));
                }
                const bool held = editor_test::step_until([] { std::this_thread::yield(); }, [this, workers] {
                    return mEntered.load(std::memory_order_acquire) == workers;
                });
                if (!held) {
                    let_go();
                }
                REQUIRE(held);
            }

            ~held_workers() {
                let_go();
            }

            held_workers(const held_workers &) = delete;
            held_workers &operator=(const held_workers &) = delete;

        private:
            void let_go() {
                mOpen.store(true, std::memory_order_release);
                for (const core::jobs::job_handle &handle : mHandles) {
                    mJobs->wait(handle);
                }
                mHandles.clear();
            }
    };

    /// <summary>
    /// How many vertices the last frame drew in the icon of the tree's row 'name', at 'depth': the filled folder and
    /// the outlined one differ.
    /// </summary>
    [[nodiscard]] usize folder_icon_vertices(std::string_view name, u16 depth) {
        for (const kit::record_item &item : items_of(kit::widget_kind::TREE_ROW)) {
            if (record().text_of(item) != name) {
                continue;
            }
            const kit::kit_context &kit = *kit::current();
            const kit::tree_row row = {.name = name, .icon = "asset.folder", .depth = depth};
            const kit::rect icon = kit::arrange_tree_row(row, item.bounds, kit.metrics(), kit.tokens()).icon;
            usize count = 0;
            for (const ImGuiWindow *window : ImGui::GetCurrentContext()->Windows) {
                if (!window->WasActive || window->DrawList == nullptr) {
                    continue;
                }
                for (const ImDrawVert &vertex : window->DrawList->VtxBuffer) {
                    count += icon.inset(-0.5f).contains(math::vec2(vertex.pos.x, vertex.pos.y)) ? 1u : 0u;
                }
            }
            return count;
        }
        FAIL("the tree shows no folder named " << name);
        return 0;
    }

    /// <summary>
    /// The row of the last frame's table that lists 'name' (a file's or a folder's), if one does.
    /// </summary>
    [[nodiscard]] std::optional<usize> listed_row(std::string_view name) {
        const std::vector<kit::record_item> rows = items_of(kit::widget_kind::TABLE_ROW);
        for (usize index = 0; index < rows.size(); ++index) {
            if (record().text_of(rows[index]).starts_with(name)) {
                return index;
            }
        }
        return std::nullopt;
    }

    /// <summary>
    /// A left click at 'point', then enough frames that the next click is a single one.
    /// </summary>
    void click_at(
      editor_test::headless_editor &editor,
      asset_browser_panel &panel,
      imgui_frame_scope &scope,
      const math::vec2 &point
    ) {
        for (const bool down : {false, true, false}) {
            scope.set_mouse(point, down);
            draw_frame(scope, panel, editor);
        }
        frames(scope, panel, editor, 30);
    }

    /// <summary>
    /// Clicks the folder named 'name' in the tree, which opens it. REQUIREd to show there.
    /// </summary>
    void open_folder(
      editor_test::headless_editor &editor,
      asset_browser_panel &panel,
      imgui_frame_scope &scope,
      std::string_view name
    ) {
        for (const kit::record_item &item : items_of(kit::widget_kind::TREE_ROW)) {
            if (record().text_of(item) == name) {
                click_at(editor, panel, scope, item.bounds.centre());
                return;
            }
        }
        FAIL("the tree shows no folder named " << name);
    }

    /// <summary>
    /// The table row of the asset at 'path' ("scenes/test.scene.json", with or without assets://), its folder (at most
    /// one level down) opened first when the table does not list it. REQUIREd to be listed then.
    /// </summary>
    [[nodiscard]] usize row_of(
      editor_test::headless_editor &editor,
      asset_browser_panel &panel,
      imgui_frame_scope &scope,
      std::string_view path
    ) {
        if (path.starts_with("assets://")) {
            path.remove_prefix(std::string_view("assets://").size());
        }
        const usize slash = path.find('/');
        const std::string_view name = slash == std::string_view::npos ? path : path.substr(slash + 1);
        if (!listed_row(name).has_value()) {
            open_folder(editor, panel, scope, slash == std::string_view::npos ? "assets" : path.substr(0, slash));
        }
        const std::optional<usize> row = listed_row(name);
        REQUIRE(row.has_value());
        return *row;
    }

    /// <summary>
    /// Where the last frame drew the tile captioned 'caption'.
    /// </summary>
    [[nodiscard, maybe_unused]] std::optional<kit::rect> tile_of(std::string_view caption) {
        for (const kit::record_item &item : items_of(kit::widget_kind::GRID_TILE)) {
            if (record().text_of(item) == caption) {
                return item.bounds;
            }
        }
        return std::nullopt;
    }

    /// <summary>
    /// The vertices of a colour token's solid colour that the panel's windows drew inside 'area' in the last frame.
    /// </summary>
    [[nodiscard]] usize vertices_of(kit::colour_token token, const kit::rect &area) {
        const theme_colour colour = kit::require_kit().tokens().colour(token);
        const ImU32 packed = IM_COL32(colour.r, colour.g, colour.b, colour.a);
        usize count = 0;
        for (const ImDrawList *list : ImGui::GetDrawData()->CmdLists) {
            for (const ImDrawVert &vertex : list->VtxBuffer) {
                if (vertex.col == packed && area.contains(math::vec2(vertex.pos.x, vertex.pos.y))) {
                    ++count;
                }
            }
        }
        return count;
    }

    /// <summary>
    /// Types into the filter, as a person does: the field stays active.
    /// </summary>
    void type_filter(
      editor_test::headless_editor &editor,
      asset_browser_panel &panel,
      imgui_frame_scope &scope,
      const char *text
    ) {
        const kit::record_item *filter = record().find("##" + std::string(asset_browser_panel::FILTER_KEY));
        REQUIRE(filter != nullptr);
        ImGui::ActivateItemByID(filter->id);
        frames(scope, panel, editor, 2);
        ImGui::GetIO().AddInputCharactersUTF8(text);
        frames(scope, panel, editor, 2);
        REQUIRE(panel.filter() == text);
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
    /// Press and release a shortcut, giving the panel time to show its editor or preview the move.
    /// </summary>
    void move_key(
      editor_test::headless_editor &editor, asset_browser_panel &panel, imgui_frame_scope &scope, ImGuiKey key
    ) {
        ImGui::GetIO().AddKeyEvent(key, true);
        draw_frame(scope, panel, editor);
        ImGui::GetIO().AddKeyEvent(key, false);
        frames(scope, panel, editor, 3);
    }

    /// <summary>
    /// A project with a prefab (prefabs/cell) and the saved test scene: rows for both.
    /// </summary>
    void make_prefab(editor_test::headless_editor &editor) {
        const std::string root = editor.create_entity("Cell");
        (void) editor.ok("prefab.create", core::json::object({{"entity", root}, {"path", "prefabs/cell"}}));
        (void) editor.ok("scene.save");
    }

    /// <summary>
    /// A project whose open scene uses some of its files, and the panel that asks before it deletes those.
    /// </summary>
    struct used_files {
        editor_test::headless_editor editor = {};
        std::filesystem::path root = editor.project_directory() / "assets";
        asset_browser_panel panel = {};
        imgui_frame_scope scope{math::vec2(1280.0f, 800.0f)};
        editor_test::ui_kit uiKit;

        std::string add_picture(const std::string &name) {
            (void) editor_test::write_tiny_png(root / name);
            const auto imported = editor.ok("asset.import", core::json::object({{"source", name}}));
            return std::string(imported.root()["uuid"].as_string());
        }

        std::string add_material(const std::string &name, const std::string &picture) {
            const auto text = "{\"textures\":{\"baseColour\":\"" + picture + "\"}}";
            editor_test::write_file_with_folders(root / name, text);
            const auto imported = editor.ok("asset.import", core::json::object({{"source", name}}));
            return std::string(imported.root()["uuid"].as_string());
        }

        /// <summary>
        /// Makes an entity that uses the asset. Any asset counts, also where a texture belongs.
        /// </summary>
        std::string use(const std::string &asset) {
            const auto sprite = core::json::object({{"texture", asset}});
            const auto made = editor.ok("entity.create", core::json::object({
              {"name", "User"}, {"components", core::json::object({{"conjure.renderer.sprite", sprite}})}
            }));
            return std::string(made.root()["guid"].as_string());
        }

        void stop_using(const std::string &entity) {
            (void) editor.ok("component.remove", core::json::object({{"entity", entity}, {"type", "sprite"}}));
        }

        [[nodiscard]] std::string used_by(const std::string &entity) {
            const auto field = core::json::object({{"entity", entity}, {"path", "sprite.texture"}});
            return std::string(editor.ok("component.get", field).root()["value"].as_string());
        }

        void delete_file(const std::string &asset, std::string_view path) {
            frames(scope, panel, editor, 2);
            panel.request_delete(editor.context(), asset, path);
            frames(scope, panel, editor, 3);
        }

        void delete_folder(std::string_view name) {
            frames(scope, panel, editor, 3);
            const auto row = listed_row(name);
            REQUIRE(row.has_value());
            click_asset_menu(editor, panel, scope, *row, asset_browser_panel::DELETE_ITEM);
            frames(scope, panel, editor, 3);
        }

        /// <summary>
        /// What each row of the question says about its file, from top to bottom.
        /// </summary>
        [[nodiscard]] static std::vector<std::string> choices() {
            std::vector<std::string> found = {};
            for (const auto &item : record().items()) {
                if (record().key_of(item) == "resolution") {
                    found.emplace_back(record().text_of(item));
                }
            }
            return found;
        }

        /// <summary>
        /// Presses the widget with this key: the one in row 'index' where every row has one.
        /// </summary>
        void press(std::string_view key, usize index = 0) {
            std::vector<ImGuiID> found = {};
            for (const auto &item : record().items()) {
                if (record().key_of(item) == key) {
                    found.push_back(item.id);
                }
            }
            CAPTURE(key);
            REQUIRE(index < found.size());
            ImGui::ActivateItemByID(found[index]);
            frames(scope, panel, editor, 3);
        }
    };
}

namespace {
    struct required_widget {
        editor_test::headless_editor editor = {};
        std::filesystem::path folder = editor.project_directory() / "assets/ui";
        std::string id = {};

        static constexpr std::string_view SLOT = "assets://ui/slot.ui.json";
        static constexpr std::string_view HUD = "assets://ui/hud.ui.json";
        static constexpr std::string_view SOURCE =
          R"({"format":"conjure.ui","version":1,"kind":"SCREEN","nextNodeId":3,"nextMemberId":1,)"
          R"("contract":{"name":"Hud"},"root":{"id":1,"type":"panel","children":[)"
          R"({"id":2,"use":"assets://ui/slot.ui.json"}]}})";

        required_widget() {
            (void) editor.ok("ui.create", core::json::object({{"path", HUD}, {"kind", "SCREEN"}}));
            editor_test::write_file_with_folders(folder / "slot.ui.json",
              R"({"format":"conjure.ui","version":1,"kind":"WIDGET","nextNodeId":2,"nextMemberId":1,)"
              R"("contract":{"name":"Slot"},"root":{"id":1,"type":"panel"}})");
            const auto imported = editor.ok("asset.import", core::json::object({{"source", "ui/slot.ui.json"}}));
            id = imported.root()["uuid"].as_string();
            // A stored use is readable even before that form can be played.
            editor_test::write_file_with_folders(folder / "hud.ui.json", SOURCE);
        }

        [[nodiscard]] core::json::document ask(bool clear) const {
            auto rows = core::json::document::array();
            if (clear) {
                rows.push_back(core::json::object({{"asset", id}, {"action", "clear"}}));
            }
            return core::json::object({{"asset", id}, {"resolutions", rows.root()}, {"dryRun", true}});
        }
    };
}

TEST_SUITE("editor/ui/panels/asset_browser_panel") {
    TEST_CASE("asset_browser_panel - a failed view save explains that the new view lasts this session") {
        editor_test::headless_editor editor = {};
        const testing::temp_directory directory = {};
        REQUIRE(std::filesystem::create_directories(directory.file(USER_SETTINGS_FILE_NAME)));
        editor.context().set_user_config_directory(directory.path());
        editor.context().set_keeps_column_widths(true);
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        frames(scope, panel, editor, 2);
        const auto toggles = items_of(kit::widget_kind::TOGGLE);
        const auto tiles = std::ranges::find_if(toggles, [](const kit::record_item &item) {
            return record().text_of(item) == "Tiles";
        });
        REQUIRE(tiles != toggles.end());
        ImGui::ActivateItemByID(tiles->id);
        frames(scope, panel, editor, 2);
        CHECK(editor.log().contains(core::log_level::WARN, "Couldn't save the Assets view. "));
        CHECK(editor.log().contains(core::log_level::WARN, "This choice lasts for this session."));
    }


    TEST_CASE("asset_browser_panel - removing a missing widget reports and preserves the required path") {
        required_widget test;
        REQUIRE(std::filesystem::remove(test.folder / "slot.ui.json"));
        auto args = test.ask(true);
        CHECK_FALSE(test.editor.send("asset.delete", args).ok);
        args.set("force", true);
        const auto preview = test.editor.ok("asset.delete", args);
        const auto dead = preview.root()["referenceRows"][0]["deadLinks"];
        REQUIRE(dead.size() == 1);
        CHECK(dead[0].as_string() == required_widget::HUD);
        args.set("expected", preview.root()["expected"]);
        args.set("dryRun", false);
        const auto result = test.editor.ok("asset.delete", args);
        REQUIRE(result.root()["brokenReferences"].size() == 1);
        CHECK(result.root()["brokenReferences"][0].as_string() == required_widget::HUD);
        CHECK(editor_test::read_text_file(test.folder / "hud.ui.json") == required_widget::SOURCE);
        const auto &database = CONJURE_REQUIRE_NOT_NULL(test.editor.context().asset_database());
        CHECK_FALSE(database.find_by_path(required_widget::SLOT).has_value());
    }

    TEST_CASE("asset_browser_panel - a missing widget offers Replace only if every use can change") {
        required_widget test;
        bool replaceable = true;
        SUBCASE("a stored widget use alone") {}
        SUBCASE("another document also inherits the widget") {
            editor_test::write_file_with_folders(test.folder / "child.ui.json",
              R"({"format":"conjure.ui","version":1,"kind":"WIDGET","extends":"assets://ui/slot.ui.json",)"
              R"("nextNodeId":1,"nextMemberId":1,"contract":{"name":"Child"}})");
            (void) test.editor.ok("asset.import", core::json::object({{"source", "ui/child.ui.json"}}));
            replaceable = false;
        }
        REQUIRE(std::filesystem::remove(test.folder / "slot.ui.json"));
        const auto preview = test.editor.ok("asset.delete", test.ask(false));
        const auto rows = preview.root()["referenceRows"];
        REQUIRE(rows.size() == 1);
        CHECK(rows[0]["canReplace"].as_bool() == replaceable);
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        panel.request_delete(test.editor.context(), test.id, required_widget::SLOT);
        REQUIRE(panel.has_pending_missing_delete());
        frames(scope, panel, test.editor, 3);
        const auto offered = [](std::string_view label) {
            for (const auto &button : items_of(kit::widget_kind::BUTTON)) {
                if (record().text_of(button) == label) {
                    return true;
                }
            }
            return false;
        };
        CHECK(offered("Remove Anyway"));
        CHECK(offered("Replace...") == replaceable);
    }

    TEST_CASE("asset_browser_panel - an existing widget refuses None with the reason even with force") {
        required_widget test;
        const auto preview = test.editor.ok("asset.delete", test.ask(false));
        const auto row = preview.root()["referenceRows"][0];
        const auto why = row["reason"].as_string();
        REQUIRE(why.find("widget") != std::string_view::npos);
        CHECK(row["canReplace"].as_bool());
        CHECK(row["deadLinks"].size() == 0);
        auto args = test.ask(true);
        args.set("force", true);
        const auto refused = test.editor.send("asset.delete", args);
        REQUIRE_FALSE(refused.ok);
        CHECK(refused.errorMessage.find(why) != std::string::npos);
        CHECK(std::filesystem::exists(test.folder / "slot.ui.json"));
        CHECK(editor_test::read_text_file(test.folder / "hud.ui.json") == required_widget::SOURCE);
    }

    TEST_CASE("asset_browser_panel - repeated Ctrl+D advances the selected prefab number") {
        editor_test::headless_editor editor = {};
        make_prefab(editor);
        editor.context().user_settings().assetsView = assets_view::LIST;
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        frames(scope, panel, editor, 2);
        open_folder(editor, panel, scope, "prefabs");
        click(editor, panel, scope, row_of(editor, panel, scope, "cell.prefab.json"));
        const auto before = editor.context().undo().cursor();
        auto &io = ImGui::GetIO();
        const auto control = io.ConfigMacOSXBehaviors ? ImGuiMod_Super : ImGuiMod_Ctrl;
        for (const auto *copy : {"assets://prefabs/cell 2.prefab.json", "assets://prefabs/cell 3.prefab.json"}) {
            io.AddKeyEvent(control, true);
            move_key(editor, panel, scope, ImGuiKey_D);
            io.AddKeyEvent(control, false);
            REQUIRE(editor_test::step_until([&] {
                editor.pump(1);
                draw_frame(scope, panel, editor);
            }, [&] {
                return panel.selected_path() == copy;
            }));
        }
        CHECK(editor.context().undo().cursor() == before + 2);
        CHECK_FALSE(editor.context().filesystem().exists("assets://prefabs/cell 2 2.prefab.json"));
        (void) editor.ok("history.undo");
        CHECK(editor.context().filesystem().exists("assets://prefabs/cell 2.prefab.json"));
        CHECK_FALSE(editor.context().filesystem().exists("assets://prefabs/cell 3.prefab.json"));
    }

    TEST_CASE("asset_browser_panel - Duplicate selects the new prefab through the menu and Ctrl+D") {
        editor_test::headless_editor editor = {};
        make_prefab(editor);
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        bool shortcut = false;
        SUBCASE("List menu") {
            editor.context().user_settings().assetsView = assets_view::LIST;
        }
        SUBCASE("Tiles shortcut") {
            editor.context().user_settings().assetsView = assets_view::TILES;
            shortcut = true;
        }
        frames(scope, panel, editor, 2);
        open_folder(editor, panel, scope, "prefabs");
        const auto before = editor.context().undo().cursor();
        const auto original = uuid_of(editor, "prefabs/cell.prefab.json");
        if (shortcut) {
            const auto tile = tile_of("cell");
            REQUIRE(tile.has_value());
            click_at(editor, panel, scope, tile->centre());
            auto &io = ImGui::GetIO();
            const auto control = io.ConfigMacOSXBehaviors ? ImGuiMod_Super : ImGuiMod_Ctrl;
            io.AddKeyEvent(control, true);
            move_key(editor, panel, scope, ImGuiKey_D);
            io.AddKeyEvent(control, false);
        } else {
            click_asset_menu(editor, panel, scope, row_of(editor, panel, scope, "cell.prefab.json"), "duplicate");
        }
        REQUIRE(editor_test::step_until([&] {
            editor.pump(1);
            draw_frame(scope, panel, editor);
        }, [&] {
            return panel.selected_path() == "assets://prefabs/cell 2.prefab.json";
        }));
        CHECK(editor.context().undo().cursor() == before + 1);
        const auto copy = uuid_of(editor, "prefabs/cell 2.prefab.json");
        CHECK(copy != original);
        CHECK(uuid_of(editor, "prefabs/cell.prefab.json") == original);
        (void) editor.ok("history.undo");
        CHECK_FALSE(editor.context().filesystem().exists("assets://prefabs/cell 2.prefab.json"));
        (void) editor.ok("history.redo");
        CHECK(uuid_of(editor, "prefabs/cell 2.prefab.json") == copy);
    }

    TEST_CASE("asset_browser_panel - a finished Duplicate leaves a selection made while it ran alone") {
        editor_test::headless_editor editor = {};
        make_prefab(editor);
        for (const std::string_view name : {"one.png", "three.png", "two.png"}) {
            const auto source = std::format("box/{}", name);
            (void) editor_test::write_tiny_png(editor.project_directory() / "assets" / std::filesystem::path(source));
            (void) editor.ok("asset.import", core::json::object({{"source", source}}));
        }
        editor.context().user_settings().assetsView = assets_view::LIST;
        std::string_view original = "";
        SUBCASE("in another folder") {
            original = "prefabs/cell.prefab.json";
        }
        SUBCASE("in the same folder") {
            original = "box/three.png";
        }
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        frames(scope, panel, editor, 2);
        click(editor, panel, scope, row_of(editor, panel, scope, original));
        const auto before = editor.context().undo().cursor();
        auto &io = ImGui::GetIO();
        const auto control = io.ConfigMacOSXBehaviors ? ImGuiMod_Super : ImGuiMod_Ctrl;
        const auto press = [&](ImGuiKey key) {
            io.AddKeyEvent(control, true);
            move_key(editor, panel, scope, key);
            io.AddKeyEvent(control, false);
            frames(scope, panel, editor, 2);
        };
        press(ImGuiKey_D);
        // The copy runs in the context's ticks, and the draws up to here tick nothing.
        click(editor, panel, scope, row_of(editor, panel, scope, "box/one.png"));
        io.AddKeyEvent(control, true);
        click(editor, panel, scope, row_of(editor, panel, scope, "box/two.png"));
        io.AddKeyEvent(control, false);
        frames(scope, panel, editor, 2);
        REQUIRE(editor.context().undo().cursor() == before);
        REQUIRE(editor_test::step_until([&] {
            editor.pump(1);
            draw_frame(scope, panel, editor);
        }, [&] {
            return editor.context().undo().cursor() == before + 1;
        }));
        editor.pump(2);
        frames(scope, panel, editor, 3);
        CHECK(panel.import_folder(editor.context()) == "box");
        CHECK(panel.selected_path() == "assets://box/two.png");
        // Cut takes both, as it would have before the copy was there.
        press(ImGuiKey_X);
        for (const std::string_view name : {"one.png", "two.png"}) {
            const auto row = listed_row(name);
            REQUIRE(row.has_value());
            CHECK(record().text_of(items_of(kit::widget_kind::TABLE_ROW)[*row]).ends_with("Cut"));
        }
    }

    TEST_CASE("asset_browser_panel - F2 edits just the prefab stem in List and Tiles and Escape cancels") {
        editor_test::headless_editor editor = {};
        make_prefab(editor);
        SUBCASE("List") {
            editor.context().user_settings().assetsView = assets_view::LIST;
        }
        SUBCASE("Tiles") {
            editor.context().user_settings().assetsView = assets_view::TILES;
        }
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        frames(scope, panel, editor, 2);
        open_folder(editor, panel, scope, "prefabs");
        const auto before = editor.context().undo().cursor();
        const auto id = uuid_of(editor, "prefabs/cell.prefab.json");
        const auto pick = [&] {
            if (editor.context().user_settings().assetsView == assets_view::TILES) {
                const auto tile = tile_of("cell");
                REQUIRE(tile.has_value());
                click_at(editor, panel, scope, tile->centre());
            } else {
                click(editor, panel, scope, row_of(editor, panel, scope, "cell.prefab.json"));
            }
            REQUIRE(panel.selected_path() == "assets://prefabs/cell.prefab.json");
            move_key(editor, panel, scope, ImGuiKey_F2);
        };
        pick();
        ImGui::GetIO().AddInputCharactersUTF8("cancelled");
        frames(scope, panel, editor, 2);
        move_key(editor, panel, scope, ImGuiKey_Escape);
        CHECK(editor.context().undo().cursor() == before);
        CHECK(uuid_of(editor, "prefabs/cell.prefab.json") == id);
        pick();
        ImGui::GetIO().AddInputCharactersUTF8("stone");
        frames(scope, panel, editor, 2);
        move_key(editor, panel, scope, ImGuiKey_Enter);
        frames(scope, panel, editor, 5);
        CHECK(editor.context().undo().cursor() == before + 1);
        CHECK(uuid_of(editor, "prefabs/stone.prefab.json") == id);
        CHECK_FALSE(editor.context().filesystem().exists("assets://prefabs/cell.prefab.json"));
        (void) editor.ok("history.undo");
        CHECK(uuid_of(editor, "prefabs/cell.prefab.json") == id);
        (void) editor.ok("history.redo");
        CHECK(uuid_of(editor, "prefabs/stone.prefab.json") == id);
    }

    TEST_CASE("asset_browser_panel - the filter keeps its text focus and menu Rename moves a whole folder") {
        editor_test::headless_editor editor = {};
        make_prefab(editor);
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        frames(scope, panel, editor, 2);
        const auto before = editor.context().undo().cursor();
        const auto id = uuid_of(editor, "prefabs/cell.prefab.json");
        SUBCASE("F2 during a search never renames the selected prefab") {
            open_folder(editor, panel, scope, "prefabs");
            click(editor, panel, scope, row_of(editor, panel, scope, "cell.prefab.json"));
            type_filter(editor, panel, scope, "ce");
            move_key(editor, panel, scope, ImGuiKey_F2);
            ImGui::GetIO().AddInputCharactersUTF8("ll");
            frames(scope, panel, editor, 2);
            CHECK(panel.filter() == "cell");
            CHECK(editor.context().undo().cursor() == before);
            CHECK(uuid_of(editor, "prefabs/cell.prefab.json") == id);
        }
        SUBCASE("the folder menu edits the folder itself") {
            click_asset_menu(editor, panel, scope, row_of(editor, panel, scope, "prefabs"), "move_rename");
            frames(scope, panel, editor, 2);
            ImGui::GetIO().AddInputCharactersUTF8("Blocks");
            frames(scope, panel, editor, 2);
            move_key(editor, panel, scope, ImGuiKey_Enter);
            frames(scope, panel, editor, 5);
            CHECK(editor.context().undo().cursor() == before + 1);
            CHECK(uuid_of(editor, "Blocks/cell.prefab.json") == id);
            CHECK_FALSE(std::filesystem::exists(editor.project_directory() / "assets/prefabs"));
            (void) editor.ok("history.undo");
            CHECK(uuid_of(editor, "prefabs/cell.prefab.json") == id);
        }
    }

    TEST_CASE("asset_browser_panel - a mixed folder and file selection moves together by Cut or drag") {
        editor_test::headless_editor editor = {};
        make_prefab(editor);
        (void) editor_test::write_tiny_png(editor.project_directory() / "assets/one.png");
        (void) editor.ok("asset.import", core::json::object({{"source", "one.png"}}));
        const auto prefab = uuid_of(editor, "prefabs/cell.prefab.json");
        const auto image = uuid_of(editor, "one.png");
        const auto before = editor.context().undo().cursor();
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        frames(scope, panel, editor, 2);
        const auto folder = row_of(editor, panel, scope, "prefabs");
        const auto file = row_of(editor, panel, scope, "one.png");
        const auto target = row_of(editor, panel, scope, "scenes");
        auto &io = ImGui::GetIO();
        const auto control = io.ConfigMacOSXBehaviors ? ImGuiMod_Super : ImGuiMod_Ctrl;
        click(editor, panel, scope, folder);
        io.AddKeyEvent(control, true);
        click(editor, panel, scope, file);
        io.AddKeyEvent(control, false);
        frames(scope, panel, editor, 2);
        SUBCASE("Escape clears both Cut marks and Paste then moves both picked rows") {
            const auto cut = [&] {
                io.AddKeyEvent(control, true);
                move_key(editor, panel, scope, ImGuiKey_X);
                io.AddKeyEvent(control, false);
                frames(scope, panel, editor, 2);
                const auto rows = items_of(kit::widget_kind::TABLE_ROW);
                REQUIRE(rows.size() > folder);
                REQUIRE(rows.size() > file);
                CHECK(record().text_of(rows[folder]).ends_with("Cut"));
                CHECK(record().text_of(rows[file]).ends_with("Cut"));
            };
            cut();
            move_key(editor, panel, scope, ImGuiKey_Escape);
            const auto rows = items_of(kit::widget_kind::TABLE_ROW);
            REQUIRE(rows.size() > folder);
            REQUIRE(rows.size() > file);
            CHECK_FALSE(record().text_of(rows[folder]).ends_with("Cut"));
            CHECK_FALSE(record().text_of(rows[file]).ends_with("Cut"));
            CHECK(editor.context().undo().cursor() == before);
            cut();
            open_folder(editor, panel, scope, "scenes");
            io.AddKeyEvent(control, true);
            move_key(editor, panel, scope, ImGuiKey_V);
            io.AddKeyEvent(control, false);
        }
        SUBCASE("release over a folder after crossing the drag threshold") {
            scope.set_mouse(row_point(file), true);
            draw_frame(scope, panel, editor);
            scope.set_mouse(row_point(target), true);
            frames(scope, panel, editor, 3);
            REQUIRE(kit::dragged_tile() == image);
            scope.set_mouse(row_point(target), false);
        }
        frames(scope, panel, editor, 8);
        CHECK(editor.context().undo().cursor() == before + 1);
        CHECK(uuid_of(editor, "scenes/one.png") == image);
        CHECK(uuid_of(editor, "scenes/prefabs/cell.prefab.json") == prefab);
        (void) editor.ok("history.undo");
        CHECK(editor.context().undo().cursor() == before);
        CHECK(uuid_of(editor, "one.png") == image);
        CHECK(uuid_of(editor, "prefabs/cell.prefab.json") == prefab);
        (void) editor.ok("history.redo");
        CHECK(uuid_of(editor, "scenes/one.png") == image);
        CHECK(uuid_of(editor, "scenes/prefabs/cell.prefab.json") == prefab);
    }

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

    TEST_CASE("asset_browser_panel - draws one row per primary asset of the open folder, with its type and status") {
        editor_test::headless_editor editor = {};
        (void) editor_test::write_tiny_png(editor.project_directory() / "assets" / "one.png");
        (void) editor.ok("asset.import", core::json::object({{"source", "one.png"}}));
        (void) editor.ok("scene.save");
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        frames(scope, panel, editor, 2);
        // The top: its folders first (a new project's two, prefabs still empty), then its asset.
        CHECK(panel.rows_drawn() == 3);
        std::vector<kit::record_item> rows = items_of(kit::widget_kind::TABLE_ROW);
        REQUIRE(rows.size() == 3);
        CHECK(record().text_of(rows[0]).starts_with("prefabs"));
        CHECK(record().text_of(rows[1]).starts_with("scenes"));
        CHECK(record().text_of(rows[0]).ends_with("Folder"));
        CHECK(record().text_of(rows[1]).ends_with("Folder"));
        const auto check_asset = [&](const kit::record_item &row, std::string_view name, std::string_view type) {
            // The name, the type and the status, in that order; the type and the status as people read them, never
            // their ids (the v10 images: "conjure.renderer.material").
            CHECK(record().text_of(row).starts_with(name));
            CHECK(record().text_of(row).find(type) != std::string_view::npos);
            CHECK(record().text_of(row).find("conjure.") == std::string_view::npos);
            CHECK(record().text_of(row).ends_with("OK"));
        };
        check_asset(rows[2], "one.png", "Texture");
        // The whole path is the row's tooltip, with the uuid.
        scope.set_mouse(row_point(2), false);
        frames(scope, panel, editor, 40);
        CHECK(label_holds("assets://one.png"));
        CHECK(label_holds(uuid_of(editor, "one.png")));
        // The folder's own asset once it is open.
        open_folder(editor, panel, scope, "scenes");
        rows = items_of(kit::widget_kind::TABLE_ROW);
        REQUIRE(rows.size() == 1);
        check_asset(rows[0], "test.scene.json", "Scene");
        scope.set_mouse(row_point(0), false);
        frames(scope, panel, editor, 40);
        CHECK(label_holds(TEST_SCENE));
        // The header: Name, Type and Status (the grips before Type and Status are header items keyed "resize").
        std::vector<kit::record_item> headers = {};
        for (const kit::record_item &item : items_of(kit::widget_kind::TABLE_HEADER)) {
            if (record().key_of(item) != "resize") {
                headers.push_back(item);
            }
        }
        REQUIRE(headers.size() == 3);
        CHECK(record().text_of(headers[0]) == "Name");
        CHECK(record().text_of(headers[1]) == "Type");
        CHECK(record().text_of(headers[2]) == "Status");
    }

    TEST_CASE("asset_browser_panel - an asset whose import the start put off says that it waits") {
        const editor_test::busy_clock busy = {};
        editor_test::headless_editor editor(editor_test::one_worker_options());
        editor.context().imports().set_clock(&busy);
        editor_test::put_off_pictures(editor, 3);
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        frames(scope, panel, editor, 2);
        const auto waiting = [] {
            usize count = 0;
            for (const kit::record_item &row : items_of(kit::widget_kind::TABLE_ROW)) {
                count += static_cast<usize>(record().text_of(row).ends_with("Waiting to import"));
            }
            return count;
        };
        CHECK(waiting() == 3);
        editor.pump(1);
        frames(scope, panel, editor, 1);
        CHECK(waiting() == 1);
        editor.pump(1);
        frames(scope, panel, editor, 1);
        CHECK(waiting() == 0);
        const std::optional<usize> row = listed_row("picture_2.png");
        REQUIRE(row.has_value());
        CHECK(record().text_of(items_of(kit::widget_kind::TABLE_ROW)[*row]).ends_with("OK"));
        editor.context().imports().set_clock(nullptr);
    }

    TEST_CASE("asset_browser_panel - the rows follow running imports a few times a second, and their end at once") {
        // Each import changed the records, so every frame of a long list copied and sorted all of them.
        const editor_test::busy_clock clock(0.02);
        editor_test::headless_editor editor(editor_test::one_worker_options());
        editor_test::put_off_pictures(editor, 12);
        editor.context().imports().set_clock(&clock);
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 1600.0f));
        editor_test::ui_kit uiKit;
        frames(scope, panel, editor, 2);
        const auto waiting = [] {
            usize count = 0;
            for (const kit::record_item &row : items_of(kit::widget_kind::TABLE_ROW)) {
                count += static_cast<usize>(record().text_of(row).ends_with("Waiting to import"));
            }
            return count;
        };
        REQUIRE(waiting() == 12);
        // A frame takes 60 ms by this clock: three looks, of which the panel's is one.
        usize rebuilds = 0;
        usize shown = waiting();
        usize importing = 0;
        while (editor.context().imports().running()) {
            editor.pump(1);
            draw_frame(scope, panel, editor);
            if (editor.context().imports().running()) {
                ++importing;
                rebuilds += static_cast<usize>(waiting() != shown);
                shown = waiting();
            }
        }
        CHECK(importing == 5);
        CHECK(rebuilds == 1);
        CHECK(waiting() == 0);
        editor.context().imports().set_clock(nullptr);
    }

    TEST_CASE("asset_browser_panel - a prefab whose import waits is placed right after it") {
        editor_test::headless_editor editor(editor_test::one_worker_options());
        make_prefab(editor);
        const std::string prefab = uuid_of(editor, "prefabs/cell.prefab.json");
        const std::filesystem::path file = editor.project_directory() / "assets" / "prefabs" / "cell.prefab.json";
        std::ofstream(file, std::ios::binary | std::ios::app) << "\n\n";
        editor_test::put_off_pictures(editor, 0);
        REQUIRE(editor.context().imports().progress().remaining == 1);
        asset_browser_panel panel = {};
        const usize undoSteps = editor.context().undo().size();
        CHECK(panel.instantiate(editor.context(), prefab));
        CHECK(editor.context().undo().size() == undoSteps);
        editor.pump(1);
        CHECK_FALSE(editor.context().imports().has_waiting_action());
        CHECK(editor_test::pump_until(editor, [&]() {
            return editor.context().undo().size() == undoSteps + 1;
        }));
    }

    TEST_CASE("asset_browser_panel - a prefab that waited is not placed in a scene opened meanwhile, and says so") {
        editor_test::headless_editor editor(editor_test::one_worker_options());
        make_prefab(editor);
        const std::string prefab = uuid_of(editor, "prefabs/cell.prefab.json");
        const std::filesystem::path file = editor.project_directory() / "assets" / "prefabs" / "cell.prefab.json";
        std::ofstream(file, std::ios::binary | std::ios::app) << "\n\n";
        editor_test::loopback_session session(editor);
        editor_test::put_off_pictures(editor, 0);
        asset_browser_panel panel = {};
        CHECK(panel.instantiate(editor.context(), prefab));
        background_imports &imports = editor.context().imports();
        REQUIRE(imports.has_waiting_action());
        // Sent while the prefab waits, so it runs first.
        const core::json::document other = core::json::object({{"name", "other"}, {"path", "scenes/o.scene.json"}});
        CHECK(session.request("scene.new", other).ok);
        REQUIRE(editor_test::pump_until(editor, [&imports]() {
            return !imports.has_waiting_action();
        }));
        editor.pump(5);
        CHECK(editor.context().undo().size() == 0);
        CHECK(editor.ok("entity.find", core::json::object({{"name", "Cell"}})).root()["total"].as_u64(9) == 0);
        CHECK(imports.take_refusal().starts_with("The prefab was not placed"));
        CHECK(imports.take_refusal().empty());
    }

    TEST_CASE("asset_browser_panel - a prefab view keeps browsing available but locks file and placement actions") {
        editor_test::headless_editor editor = {};
        make_prefab(editor);
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        frames(scope, panel, editor, 2);
        const auto steps = editor.context().undo().size();
        const auto cell = [&] { return row_of(editor, panel, scope, "prefabs/cell.prefab.json"); };
        double_click(editor, panel, scope, cell());
        REQUIRE(editor.context().viewed_prefab() != nullptr);
        frames(scope, panel, editor, 2);
        const auto locked = [](std::string_view key) {
            return CONJURE_REQUIRE_NOT_NULL(record().find(key)).has(kit::item_state_flags::DISABLED);
        };
        CHECK(locked("##" + std::string(asset_browser_panel::IMPORT_FIELD_KEY)));
        CHECK_FALSE(locked("##" + std::string(asset_browser_panel::FILTER_KEY)));
        right_click(editor, panel, scope, cell());
        CHECK(locked(asset_browser_panel::REIMPORT_ITEM));
        CHECK(locked(asset_browser_panel::INSTANTIATE_ITEM));
        CHECK(locked(asset_browser_panel::DELETE_ITEM));
        CHECK(locked("move_rename"));
        CHECK(editor.context().undo().size() == steps);
    }

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    TEST_CASE("asset_browser_panel - model activation opens its tab but the menu still asks for Properties") {
        editor_test::headless_editor editor = {};
        const auto id = editor_ui_test::register_elm(editor);
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        frames(scope, panel, editor, 2);
        const auto row = [&] { return row_of(editor, panel, scope, "elm.gltf"); };
        double_click(editor, panel, scope, row());
        const auto opened = panel.take_properties_request();
        REQUIRE(opened.has_value());
        CHECK(opened->uuid == id);
        CHECK(opened->open);
        CHECK(opened->model);
        click_asset_menu(editor, panel, scope, row(), asset_browser_panel::PROPERTIES_ITEM);
        const auto menu = panel.take_properties_request();
        REQUIRE(menu.has_value());
        CHECK(menu->uuid == id);
        CHECK(menu->open);
        CHECK_FALSE(menu->model);
    }
#endif

    TEST_CASE("asset_browser_panel - a double click waits for the prefab in that scene and project only") {
        editor_test::headless_editor editor(editor_test::one_worker_options());
        make_prefab(editor);
        const auto other = editor.project_directory() / "second";
        editor_test::write_project(other, "second");
        editor.trust_project(other);
        editor_test::loopback_session session(editor);
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        frames(scope, panel, editor, 2);
        const auto file = editor.project_directory() / "assets" / "prefabs" / "cell.prefab.json";
        std::ofstream(file, std::ios::binary | std::ios::app) << "\n\n";
        editor_test::put_off_pictures(editor, 0);
        auto &context = editor.context();
        const usize steps = context.undo().size();
        double_click(editor, panel, scope, row_of(editor, panel, scope, "prefabs/cell.prefab.json"));
        REQUIRE(context.imports().has_waiting_action());
        REQUIRE(context.viewed_prefab() == nullptr);

        SUBCASE("the same scene") {
            REQUIRE(editor_test::pump_until(editor, [&] { return context.viewed_prefab() != nullptr; }));
            CHECK(context.undo().size() == steps);
            context.leave_prefab();
        }
        SUBCASE("the scene changed") {
            const auto scene = core::json::object({{"name", "other"}, {"path", "scenes/o.scene.json"}});
            REQUIRE(session.request("scene.new", scene).ok);
            CHECK(context.scene_path() == "assets://scenes/o.scene.json");
        }
        SUBCASE("the project changed") {
            const auto project = core::json::object({{"path", other.generic_string()}, {"discard", true}});
            REQUIRE(session.request("project.open", project).ok);
            REQUIRE(editor_test::pump_until(editor, [&] {
                return context.project() && context.project()->description().name == "second";
            }));
        }
        REQUIRE(editor_test::pump_until(editor, [&] { return !context.imports().has_waiting_action(); }));
        CHECK(context.viewed_prefab() == nullptr);
        // Selection can follow into an already open Properties tab. Activation must not open it.
        const auto following = panel.take_properties_request();
        if (following) {
            CHECK_FALSE(following->open);
        }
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
        // The project's folders and file alone, in the list and in the tree.
        CHECK(panel.rows_drawn() == 3);
        CHECK(listed_row("scenes").has_value());
        CHECK(listed_row("one.png").has_value());
        CHECK_FALSE(listed_row("extra.png").has_value());
        CHECK(tree_names() == std::vector<std::string>{"assets", "prefabs", "scenes"});
        // Nor does the filter, which looks in every folder, find it.
        type_filter(editor, panel, scope, "png");
        CHECK(panel.rows_drawn() == 1);
        CHECK(listed_row("one.png").has_value());
    }

    TEST_CASE("asset_browser_panel - names are drawn in the code font, the other columns in the UI font") {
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
        REQUIRE(panel.rows_drawn() == 2);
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
        CHECK(panel.rows_drawn() == 2);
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
        REQUIRE(panel.rows_drawn() == 3);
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
        CHECK(record().text_of(items_of(kit::widget_kind::TABLE_ROW)[0]).starts_with("one.png"));
    }

    TEST_CASE("asset_browser_panel - the tree shows the folders assets lie in, and a click opens one") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("scene.save");
        const std::filesystem::path assets = editor.project_directory() / "assets";
        for (const std::string_view path : {"textures/cell.png", "textures/ui/icon.png", "textures-old/gone.png"}) {
            (void) editor_test::write_tiny_png(assets / path);
            (void) editor.ok("asset.import", core::json::object({{"source", path}}));
        }
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        frames(scope, panel, editor, 2);
        // The top's folders, textures (which holds one) still closed.
        CHECK(tree_names() == std::vector<std::string>{"assets", "prefabs", "scenes", "textures", "textures-old"});
        CHECK(panel.rows_drawn() == 4);
        CHECK(panel.import_folder(editor.context()).empty());
        // A click opens a folder: its own folders first, then its files by name.
        open_folder(editor, panel, scope, "textures");
        CHECK(panel.import_folder(editor.context()) == "textures");
        CHECK(panel.rows_drawn() == 2);
        CHECK(listed_row("ui") == std::optional<usize>(0));
        CHECK(listed_row("cell.png") == std::optional<usize>(1));
        CHECK(tree_names().size() == 5);
        // A double click on a folder's row goes in, and the tree opens down to it.
        double_click(editor, panel, scope, 0);
        CHECK(panel.import_folder(editor.context()) == "textures/ui");
        CHECK(panel.rows_drawn() == 1);
        CHECK(listed_row("icon.png").has_value());
        CHECK(tree_names() ==
              std::vector<std::string>{"assets", "prefabs", "scenes", "textures", "ui", "textures-old"});
        // The open folder is the tree's selected row.
        for (const kit::record_item &item : items_of(kit::widget_kind::TREE_ROW)) {
            CHECK((item.text == kit::colour_token::ACCENT_TEXT) == (record().text_of(item) == "ui"));
        }
        // Its last asset deleted: the folder is still there, and says it is empty.
        (void) editor.ok("asset.delete", core::json::object({{"asset", "textures/ui/icon.png"}}));
        frames(scope, panel, editor, 2);
        CHECK(panel.import_folder(editor.context()) == "textures/ui");
        CHECK(panel.rows_drawn() == 0);
        const kit::record_item *empty = record().find(asset_browser_panel::EMPTY_FOLDER_KEY);
        REQUIRE(empty != nullptr);
        CHECK(record().text_of(*empty) == "This folder is empty");
        CHECK(tree_names().size() == 6);
        // The folder itself removed outside the editor: the nearest one that is still there is shown.
        std::error_code removed = {};
        REQUIRE(std::filesystem::remove(assets / "textures" / "ui", removed));
        REQUIRE(tree_comes_to(editor, panel, scope, {"assets", "prefabs", "scenes", "textures", "textures-old"}));
        CHECK(panel.import_folder(editor.context()) == "textures");
        CHECK(panel.rows_drawn() == 1);
        CHECK(listed_row("cell.png").has_value());
    }

    TEST_CASE("asset_browser_panel - empty folders show, by an outlined icon until an asset lies in or below them") {
        editor_test::headless_editor editor = {};
        const std::filesystem::path assets = editor.project_directory() / "assets";
        (void) editor_test::write_tiny_png(assets / "cells" / "cell.png");
        (void) editor.ok("asset.import", core::json::object({{"source", "cells/cell.png"}}));
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        REQUIRE(tree_comes_to(editor, panel, scope, {"assets", "cells", "prefabs", "scenes"}));
        // One made by the command, one outside the editor with only a folder in it; a hidden one stays out.
        (void) editor.ok("asset.create_folder", core::json::object({{"path", "blank"}}));
        std::filesystem::create_directories(assets / "music" / "loops");
        std::filesystem::create_directories(assets / ".git" / "objects");
        REQUIRE(tree_comes_to(editor, panel, scope, {"assets", "blank", "cells", "music", "prefabs", "scenes"}));
        CHECK(listed_row("blank") == std::optional<usize>(0));
        CHECK(listed_row("music") == std::optional<usize>(2));
        const usize filled = folder_icon_vertices("cells", 1);
        const usize outlined = folder_icon_vertices("blank", 1);
        REQUIRE(filled != 0);
        REQUIRE(outlined != 0);
        REQUIRE(filled != outlined);
        CHECK(folder_icon_vertices("music", 1) == outlined);
        // The first asset below it fills it and the folder above, the last one gone empties both.
        (void) editor_test::write_tiny_png(assets / "music" / "loops" / "cover.png");
        (void) editor.ok("asset.import", core::json::object({{"source", "music/loops/cover.png"}}));
        frames(scope, panel, editor, 1);
        CHECK(folder_icon_vertices("music", 1) == filled);
        CHECK(folder_icon_vertices("blank", 1) == outlined);
        const auto original = uuid_of(editor, "music/loops/cover.png");
        REQUIRE_FALSE(original.empty());
        (void) editor.ok("asset.delete", core::json::object({{"asset", "music/loops/cover.png"}}));
        frames(scope, panel, editor, 1);
        CHECK(folder_icon_vertices("music", 1) == outlined);
        // A file deleted outside the editor keeps its row, but fills no folder, whether the folder is there or not.
        (void) editor.ok("history.undo");
        frames(scope, panel, editor, 1);
        REQUIRE(folder_icon_vertices("music", 1) == filled);
        std::error_code failure = {};
        REQUIRE(std::filesystem::remove(assets / "music" / "loops" / "cover.png", failure));
        CONJURE_REQUIRE_OK(editor.context().asset_database()->scan());
        frames(scope, panel, editor, 1);
        CHECK(folder_icon_vertices("music", 1) == outlined);
        // The folder too: its row in the list is all that keeps it in the tree.
        REQUIRE(std::filesystem::remove_all(assets / "music", failure) > 0);
        std::filesystem::create_directories(assets / "later");
        REQUIRE(tree_comes_to(
          editor,
          panel,
          scope,
          {"assets", "blank", "cells", "later", "music", "prefabs", "scenes"}
        ));
        CHECK(folder_icon_vertices("music", 1) == outlined);
        REQUIRE(std::filesystem::remove(assets / "later", failure));
        REQUIRE(tree_comes_to(editor, panel, scope, {"assets", "blank", "cells", "music", "prefabs", "scenes"}));
        std::filesystem::create_directories(assets / "music" / "loops");
        (void) editor_test::write_tiny_png(assets / "music" / "loops" / "cover.png");
        CONJURE_REQUIRE_OK(editor.context().asset_database()->scan());
        frames(scope, panel, editor, 1);
        CHECK(folder_icon_vertices("music", 1) == filled);
        const auto sidecar = assets / "music" / "loops" / "cover.png.meta";
        const auto metadata = assets::parse_asset_meta(editor_test::read_text_file(sidecar));
        CONJURE_REQUIRE_OK(metadata);
        const auto replacement = uuid_of(editor, "music/loops/cover.png");
        CAPTURE(original);
        CAPTURE(replacement);
        REQUIRE(replacement == metadata->id.to_string());
        REQUIRE(replacement != original);
        // Same name and pixels, different asset. Only a new deletion owns this replacement.
        {
            const testing::log_capture logs = {};
            (void) editor.ok("history.redo");
            CHECK(logs.contains(core::log_level::WARN, "music/loops/cover.png"));
            CHECK(logs.count(core::log_level::WARN) == 1);
        }
        frames(scope, panel, editor, 1);
        CHECK(folder_icon_vertices("music", 1) == filled);
        CHECK(uuid_of(editor, "music/loops/cover.png") == replacement);
        (void) editor.ok("asset.delete", core::json::object({{"asset", "music/loops/cover.png"}}));
        frames(scope, panel, editor, 1);
        CHECK(folder_icon_vertices("music", 1) == outlined);
        // Undo of the new deletion fills the folder again.
        (void) editor.ok("history.undo");
        frames(scope, panel, editor, 1);
        CHECK(folder_icon_vertices("music", 1) == filled);
        (void) editor.ok("history.redo");
        (void) editor.ok("asset.create_folder", core::json::object({{"path", "zebra"}}));
        REQUIRE(tree_comes_to(
          editor,
          panel,
          scope,
          {"assets", "blank", "cells", "music", "prefabs", "scenes", "zebra"}
        ));
        (void) editor.ok("history.undo");
        REQUIRE(tree_comes_to(editor, panel, scope, {"assets", "blank", "cells", "music", "prefabs", "scenes"}));
    }

    TEST_CASE("asset_browser_panel - copying follows the selection and revealing follows the clicked file") {
        editor_test::headless_editor editor = {};
        const auto root = editor.project_directory() / "assets";
        for (const std::string_view path : {"a.png", "b.png", "c.png"}) {
            (void) editor_test::write_tiny_png(root / path);
            (void) editor.ok("asset.import", core::json::object({{"source", path}}));
        }
        std::vector<std::filesystem::path> shown = {};
        editor.context().set_file_opener([&](const std::filesystem::path &file, bool showInFolder) {
            CHECK(showInFolder);
            shown.push_back(file);
            return core::result<void>::success();
        });
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        // Install this case's capture after the kit has installed its private clipboard.
        capture_clipboard();
        frames(scope, panel, editor, 2);
        const auto first = row_of(editor, panel, scope, "a.png");
        const auto second = row_of(editor, panel, scope, "b.png");
        auto &io = ImGui::GetIO();
        const auto control = io.ConfigMacOSXBehaviors ? ImGuiMod_Super : ImGuiMod_Ctrl;
        const auto add = [&](usize row) {
            io.AddKeyEvent(control, true);
            click(editor, panel, scope, row);
            io.AddKeyEvent(control, false);
            frames(scope, panel, editor, 2);
        };
        click(editor, panel, scope, second);
        SUBCASE("three files in row order") {
            add(first);
            add(row_of(editor, panel, scope, "c.png"));
            click_asset_menu(editor, panel, scope, second, "copy_relative_path");
            CHECK(sClipboard == "assets://a.png\nassets://b.png\nassets://c.png");
            click_asset_menu(editor, panel, scope, first, "copy_path");
            CHECK(sClipboard == dropped_path((root / "a.png").make_preferred()) + "\n" +
              dropped_path((root / "b.png").make_preferred()) + "\n" + dropped_path((root / "c.png").make_preferred()));
            click_asset_menu(editor, panel, scope, second, "copy_uuid");
            CHECK(sClipboard == uuid_of(editor, "a.png") + "\n" + uuid_of(editor, "b.png") + "\n" +
              uuid_of(editor, "c.png"));
            click_asset_menu(editor, panel, scope, second, "show_in_folder");
            CHECK(shown == std::vector<std::filesystem::path>{root / "b.png"});
        }
        SUBCASE("a folder and a file") {
            add(row_of(editor, panel, scope, "scenes"));
            click_asset_menu(editor, panel, scope, second, "copy_relative_path");
            CHECK(sClipboard == "assets://scenes\nassets://b.png");
            right_click(editor, panel, scope, second);
            const auto &copy = CONJURE_REQUIRE_NOT_NULL(record().find("copy_uuid"));
            CHECK(has_flag(copy.state, kit::item_state_flags::DISABLED));
        }
        SUBCASE("a source removed outside the editor") {
            const auto id = uuid_of(editor, "b.png");
            REQUIRE(std::filesystem::remove(root / "b.png"));
            right_click(editor, panel, scope, second);
            const auto disabled = [](std::string_view key) {
                return has_flag(CONJURE_REQUIRE_NOT_NULL(record().find(key)).state, kit::item_state_flags::DISABLED);
            };
            CHECK(disabled("show_in_folder"));
            CHECK_FALSE(disabled("copy_relative_path"));
            CHECK_FALSE(disabled("copy_path"));
            CHECK_FALSE(disabled("copy_uuid"));
            ImGui::ActivateItemByID(CONJURE_REQUIRE_NOT_NULL(record().find("copy_uuid")).id);
            frames(scope, panel, editor, 2);
            CHECK(sClipboard == id);
        }
        SUBCASE("the tree root") {
            const auto tree = items_of(kit::widget_kind::TREE_ROW);
            REQUIRE_FALSE(tree.empty());
            right_click_at(editor, panel, scope, tree.front().bounds.centre());
            ImGui::ActivateItemByID(CONJURE_REQUIRE_NOT_NULL(record().find("copy_relative_path")).id);
            frames(scope, panel, editor, 2);
            CHECK(sClipboard == "assets://");
        }
    }

    TEST_CASE("asset_browser_panel - reveal stays enabled for files and folders past the Windows path limit") {
        editor_test::headless_editor_options options = {};
        options.projectFolder = [](const testing::temp_directory &directory) { return directory.deep(); };
        editor_test::headless_editor editor(options);
        REQUIRE(editor.project_directory().native().size() >= testing::PAST_MAX_PATH);
        (void) editor.ok("scene.save");
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        frames(scope, panel, editor, 2);
        SUBCASE("the saved scene") {
            right_click(editor, panel, scope, row_of(editor, panel, scope, TEST_SCENE));
        }
        SUBCASE("its folder") {
            right_click(editor, panel, scope, row_of(editor, panel, scope, "scenes"));
        }
        const auto &reveal = CONJURE_REQUIRE_NOT_NULL(record().find(asset_browser_panel::SHOW_IN_FOLDER_ITEM));
        CHECK_FALSE(has_flag(reveal.state, kit::item_state_flags::DISABLED));
    }

    TEST_CASE("regression - an open row menu never acts on the asset that a new row puts in its place") {
        editor_test::headless_editor editor = {};
        const std::filesystem::path assets = editor.project_directory() / "assets";
        for (const std::string_view path : {"a.png", "b.png"}) {
            (void) editor_test::write_tiny_png(assets / path);
            (void) editor.ok("asset.import", core::json::object({{"source", path}}));
        }
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        frames(scope, panel, editor, 2);
        right_click(editor, panel, scope, row_of(editor, panel, scope, "b.png"));
        REQUIRE(menu_labels().size() == 10);
        CHECK(panel.selected_path() == "assets://b.png");
        const kit::record_item *item = record().find(asset_browser_panel::DELETE_ITEM);
        REQUIRE(item != nullptr);
        const u32 deleteId = item->id;
        // A folder made meanwhile (by an AI client) comes before the files: a.png is where b.png was.
        (void) editor.ok("asset.create_folder", core::json::object({{"path", "audio"}}));
        REQUIRE(editor_test::step_until([&] {
            draw_frame(scope, panel, editor);
        }, [&] {
            return listed_row("audio").has_value();
        }));
        draw_frame(scope, panel, editor);
        CHECK(panel.selected_path() == "assets://b.png");
        CHECK(menu_labels().empty());
        ImGui::ActivateItemByID(deleteId);
        frames(scope, panel, editor, 3);
        CHECK(std::filesystem::is_regular_file(assets / "a.png"));
        // Opened again, it is b.png's.
        right_click(editor, panel, scope, row_of(editor, panel, scope, "b.png"));
        CHECK(menu_labels().size() == 10);
        ImGui::ActivateItemByID(record().find(asset_browser_panel::DELETE_ITEM)->id);
        frames(scope, panel, editor, 3);
        CHECK_FALSE(std::filesystem::exists(assets / "b.png"));
        CHECK(std::filesystem::is_regular_file(assets / "a.png"));
    }

    TEST_CASE("asset_browser_panel - collapsing a folder above the open one opens it") {
        editor_test::headless_editor editor = {};
        const std::filesystem::path assets = editor.project_directory() / "assets";
        std::filesystem::create_directories(assets / "art" / "ui");
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        REQUIRE(tree_comes_to(editor, panel, scope, {"assets", "art", "prefabs", "scenes"}));
        open_folder(editor, panel, scope, "art");
        double_click(editor, panel, scope, *listed_row("ui"));
        REQUIRE(panel.import_folder(editor.context()) == "art/ui");
        REQUIRE(tree_names().size() == 5);
        const auto click_chevron = [&](std::string_view name, u16 depth) {
            for (const kit::record_item &item : items_of(kit::widget_kind::TREE_ROW)) {
                if (record().text_of(item) == name) {
                    const kit::kit_context &kit = *kit::current();
                    const kit::tree_row row = {
                      .name = name,
                      .icon = "asset.folder",
                      .depth = depth,
                      .hasChildren = true,
                    };
                    const kit::tree_row_parts parts =
                      kit::arrange_tree_row(row, item.bounds, kit.metrics(), kit.tokens());
                    click_at(editor, panel, scope, parts.chevron.centre());
                    return;
                }
            }
            FAIL("the tree shows no folder named " << name);
        };
        click_chevron("art", 1);
        CHECK(tree_names().size() == 4);
        CHECK(panel.import_folder(editor.context()) == "art");
        CHECK(listed_row("ui").has_value());
        // Expanded again, nothing else is opened.
        click_chevron("art", 1);
        CHECK(tree_names().size() == 5);
        CHECK(panel.import_folder(editor.context()) == "art");
    }

    TEST_CASE("asset_browser_panel - a panel too narrow for the tree shows the list alone") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("scene.save");
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        frames(scope, panel, editor, 2);
        const auto draw_at = [&](f32 width) {
            for (int frame = 0; frame < 3; ++frame) {
                panel.update(editor.context());
                scope.begin_frame();
                {
                    const editor_test::kit_frame kitFrame(editor.context());
                    ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f), ImGuiCond_Always);
                    ImGui::SetNextWindowSize(ImVec2(width, 500.0f), ImGuiCond_Always);
                    panel.draw(editor.context());
                }
                scope.end_frame();
            }
        };
        const usize folders = tree_names().size();
        draw_at(190.0f);
        CHECK(tree_names().empty());
        CHECK(panel.rows_drawn() == 2);
        // The strip keeps List, Tiles and Import inside the panel down to a narrow side column: the filter gives way.
        const auto strip_end = [] {
            return record().find(asset_browser_panel::IMPORT_KEY)->bounds.max.x;
        };
        const auto filter_width = [] {
            return items_of(kit::widget_kind::SEARCH_FIELD).front().bounds.width();
        };
        draw_at(900.0f);
        CHECK(strip_end() <= 900.0f);
        const f32 wide = filter_width();
        CHECK(wide == doctest::Approx(200.0f));
        draw_at(330.0f);
        CHECK(strip_end() <= 330.0f);
        CHECK(filter_width() < wide);
        CHECK(filter_width() >= 100.0f);
        draw_at(900.0f);
        CHECK(tree_names().size() == folders);
        const kit::rect tree = items_of(kit::widget_kind::TREE_ROW)[0].bounds;
        CHECK(tree.max.x <= items_of(kit::widget_kind::TABLE_ROW)[0].bounds.min.x);
    }

    TEST_CASE("asset_browser_panel - the import field spells a folder typed in another letter case as the disk does") {
        editor_test::headless_editor editor = {};
        const std::filesystem::path assets = editor.project_directory() / "assets";
        (void) editor_test::write_tiny_png(assets / "textures" / "cell.png");
        if (!std::filesystem::exists(assets / "Textures")) {
            MESSAGE("this disk tells letter case apart: nothing to check");
            return;
        }
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        frames(scope, panel, editor, 2);
        const kit::record_item *field = record().find("##" + std::string(asset_browser_panel::IMPORT_FIELD_KEY));
        REQUIRE(field != nullptr);
        ImGui::ActivateItemByID(field->id);
        frames(scope, panel, editor, 2);
        ImGui::GetIO().AddInputCharactersUTF8("Textures/Cell.png");
        frames(scope, panel, editor, 2);
        ImGui::ActivateItemByID(record().find(asset_browser_panel::IMPORT_KEY)->id);
        frames(scope, panel, editor, 3);
        CHECK(tree_names() == std::vector<std::string>{"assets", "prefabs", "scenes", "textures"});
        CHECK_FALSE(uuid_of(editor, "textures/cell.png").empty());
    }

    TEST_CASE("asset_browser_panel - #495 unknown files keep a folder nonempty without becoming rows") {
        editor_test::headless_editor editor = {};
        const auto note = editor.project_directory() / "assets" / "Notes" / "private.txt";
        REQUIRE(write_bytes(note, {std::byte{1}}));
        SUBCASE("seen by the folder job alone") {}
        SUBCASE("already registered without an importer") {
            auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
            CONJURE_REQUIRE_OK(database.add_file("assets://Notes/private.txt"));
        }
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        REQUIRE(tree_comes_to(editor, panel, scope, {"assets", "Notes", "prefabs", "scenes"}));
        open_folder(editor, panel, scope, "Notes");
        REQUIRE(panel.import_folder(editor.context()) == "Notes");
        CHECK(panel.rows_drawn() == 0);
        const auto &empty = CONJURE_REQUIRE_NOT_NULL(record().find(asset_browser_panel::EMPTY_FOLDER_KEY));
        CHECK(record().text_of(empty) == "Folder has no assets, but is not empty");
        const auto &action = CONJURE_REQUIRE_NOT_NULL(record().find("action"));
        CHECK(record().text_of(action) == "Open in Explorer");
        CHECK_FALSE(listed_row("private.txt").has_value());
        const auto dry = editor.ok("asset.delete_folder", core::json::object({{"path", "Notes"}, {"dryRun", true}}));
        CHECK(dry.root()["fileCount"].as_u64(0) == 1);
    }

    TEST_CASE("asset_browser_panel - #495 unknown files stay hidden beside assets and after removal") {
        editor_test::headless_editor editor = {};
        auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        const auto assetsPath = editor.project_directory() / "assets";
        const auto note = assetsPath / "notes.txt";
        REQUIRE(write_bytes(note, {std::byte{1}}));
        auto unknown = database.add_file("assets://notes.txt");
        CONJURE_REQUIRE_OK(unknown);
        (void) editor_test::write_tiny_png(assetsPath / "wall.png");
        auto image = database.add_file("assets://wall.png");
        CONJURE_REQUIRE_OK(image);
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        frames(scope, panel, editor, 2);
        REQUIRE(listed_row("wall.png").has_value());
        CHECK_FALSE(listed_row("notes.txt").has_value());
        CHECK(record().find(asset_browser_panel::EMPTY_FOLDER_KEY) == nullptr);
        SUBCASE("a deleted stray is still a stray") {
            REQUIRE(std::filesystem::remove(note));
            CONJURE_REQUIRE_OK(database.mark_source_missing(unknown.value()));
            frames(scope, panel, editor, 2);
            CHECK_FALSE(listed_row("notes.txt").has_value());
            CHECK(listed_row("wall.png").has_value());
        }
        SUBCASE("a named but unavailable importer keeps the asset visible") {
            auto meta = database.read_meta(image.value());
            CONJURE_REQUIRE_OK(meta);
            meta.value().importerId = "absent.plugin";
            CONJURE_REQUIRE_OK(database.write_meta(image.value(), meta.value()));
            frames(scope, panel, editor, 2);
            const auto index = listed_row("wall.png");
            REQUIRE(index.has_value());
            CHECK(record().text_of(items_of(kit::widget_kind::TABLE_ROW)[*index]).ends_with("No importer"));
            CHECK_FALSE(listed_row("notes.txt").has_value());
        }
    }

    TEST_CASE("asset_browser_panel - #495 a scanned folder shows even before the listing finds its unknown file") {
        editor_test::headless_editor editor = {};
        const auto note = editor.project_directory() / "assets" / "Notes" / "private";
        REQUIRE(write_bytes(note, {std::byte{1}}));
        auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        CONJURE_REQUIRE_OK(database.add_file("assets://Notes/private"));
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        {
            const held_workers held(editor);
            for (int frame = 0; frame < 3; ++frame) {
                draw_frame(scope, panel, editor);
            }
            CHECK(listed_row("Notes").has_value());
            std::filesystem::rename(note.parent_path(), editor.project_directory() / "assets" / "Moved");
        }
        REQUIRE(tree_comes_to(editor, panel, scope, {"assets", "Moved", "prefabs", "scenes"}));
        CHECK_FALSE(listed_row("Notes").has_value());
    }

    TEST_CASE("asset_browser_panel - #495 an unrelated import keeps the last listing until the next one lands") {
        editor_test::headless_editor editor = {};
        const auto assetsPath = editor.project_directory() / "assets";
        REQUIRE(write_bytes(assetsPath / "Notes/private.txt", {std::byte{1}}));
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        {
            const held_workers held(editor);
            draw_frame(scope, panel, editor);
            CHECK(record().find(asset_browser_panel::NO_ASSETS_KEY) == nullptr);
            CHECK(record().find(asset_browser_panel::EMPTY_FOLDER_KEY) == nullptr);
        }
        REQUIRE(tree_comes_to(editor, panel, scope, {"assets", "Notes", "prefabs", "scenes"}));
        open_folder(editor, panel, scope, "Notes");
        REQUIRE(record().find("action") != nullptr);
        (void) editor_test::write_tiny_png(assetsPath / "brick.png");
        const held_workers held(editor);
        auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        CONJURE_REQUIRE_OK(database.add_file("assets://brick.png"));
        frames(scope, panel, editor, 3);
        const auto &empty = CONJURE_REQUIRE_NOT_NULL(record().find(asset_browser_panel::EMPTY_FOLDER_KEY));
        CHECK(record().text_of(empty) == "Folder has no assets, but is not empty");
        CHECK(record().find("action") != nullptr);
    }

    TEST_CASE("asset_browser_panel - #495 a linked unknown file is neither a folder nor an asset") {
        editor_test::headless_editor editor = {};
        const auto root = editor.project_directory();
        const auto target = root / "other.txt";
        REQUIRE(write_bytes(target, {std::byte{1}}));
        const auto note = root / "assets/Notes/shortcut.txt";
        REQUIRE(std::filesystem::create_directories(note.parent_path()));
        std::error_code error = {};
        std::filesystem::create_symlink(target, note, error);
        if (error && CONJURE_PLATFORM_WINDOWS != 0) {
            MESSAGE("A file symlink requires Windows developer mode or privilege.");
            return;
        }
        auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        REQUIRE_FALSE(error);
        CONJURE_REQUIRE_OK(database.add_file("assets://Notes/shortcut.txt"));
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        REQUIRE(tree_comes_to(editor, panel, scope, {"assets", "Notes", "prefabs", "scenes"}));
        open_folder(editor, panel, scope, "Notes");
        CHECK_FALSE(listed_row("shortcut.txt").has_value());
        CHECK(tree_names() == std::vector<std::string>{"assets", "Notes", "prefabs", "scenes"});
        const auto &empty = CONJURE_REQUIRE_NOT_NULL(record().find(asset_browser_panel::EMPTY_FOLDER_KEY));
        CHECK(record().text_of(empty) == "Folder has no assets, but is not empty");
    }

    TEST_CASE("asset_browser_panel - a project with folders and no asset yet shows them") {
        editor_test::headless_editor editor = {};
        std::filesystem::create_directories(editor.project_directory() / "assets" / "art" / "ui");
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        REQUIRE(tree_comes_to(editor, panel, scope, {"assets", "art", "prefabs", "scenes"}));
        CHECK(record().find(asset_browser_panel::NO_ASSETS_KEY) == nullptr);
        REQUIRE(listed_row("art") == std::optional<usize>(0));
        double_click(editor, panel, scope, 0);
        CHECK(listed_row("ui") == std::optional<usize>(0));
        double_click(editor, panel, scope, 0);
        CHECK(panel.import_folder(editor.context()) == "art/ui");
        CHECK(record().find(asset_browser_panel::EMPTY_FOLDER_KEY) != nullptr);
    }

    TEST_CASE("regression - after another project is opened no draw shows a folder of the one before") {
        // The panel went on drawing the folders it had until the next pass, up to a second later, and a pass of the
        // old project that nobody had taken over yet brought its folders into the new one's tree.
        editor_test::headless_editor editor = {};
        const std::filesystem::path assets = editor.project_directory() / "assets";
        std::filesystem::create_directories(assets / "first_only");
        const std::filesystem::path other = editor.project_directory() / "second";
        editor_test::write_project(other, "second");
        std::filesystem::create_directories(other / "assets" / "second_only");
        editor.trust_project(other);
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        REQUIRE(tree_comes_to(editor, panel, scope, {"assets", "first_only", "prefabs", "scenes"}));
        SUBCASE("which it had listed") {}
        SUBCASE("which a pass found after the last draw") {
            std::filesystem::create_directories(assets / "late_only");
            const held_workers held(editor);
            editor.context().note_asset_folders_changed();
            draw_frame(scope, panel, editor);
            REQUIRE(tree_names().size() == 4);
        }
        (void) editor.ok("project.open", core::json::object({{"path", other.generic_string()}, {"discard", true}}));
        editor.pump(1);
        REQUIRE(editor.context().project()->description().name == "second");
        // The first draw shows none of them and starts the new project's pass at once; the next one shows its folder.
        draw_frame(scope, panel, editor);
        for (const std::string &name : tree_names()) {
            CAPTURE(name);
            CHECK(name == "assets");
        }
        CONJURE_REQUIRE_NOT_NULL(editor.context().engine_context().jobs).wait_idle();
        draw_frame(scope, panel, editor);
        CHECK(tree_names() == std::vector<std::string>{"assets", "second_only"});
    }

    TEST_CASE("asset_browser_panel - a dropped folder brings its empty subfolders, one undo step for all") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("scene.save");
        const testing::temp_directory outside("drop");
        const std::filesystem::path assets = editor.project_directory() / "assets";
        (void) editor_test::write_tiny_png(outside.path() / "Level" / "art" / "tile.png");
        std::filesystem::create_directories(outside.path() / "Level" / "sounds" / "steps");
        std::filesystem::create_directories(outside.path() / "Level" / ".cache");
        std::filesystem::create_directories(outside.path() / "Later");
        asset_browser_panel panel = {};
        const usize steps = editor.context().undo().size();
        SUBCASE("beside files") {
            const std::array<std::string, 1> drop = {dropped_path(outside.path() / "Level")};
            panel.import_files(editor.context(), drop);
            finish_import(editor, panel);
            CHECK(std::filesystem::is_regular_file(assets / "Level" / "art" / "tile.png"));
            CHECK(std::filesystem::is_directory(assets / "Level" / "sounds" / "steps"));
            CHECK_FALSE(std::filesystem::exists(assets / "Level" / ".cache"));
            REQUIRE(editor.context().undo().size() == steps + 1);
            CHECK(editor.context().undo().entries().back()->label == "Import 1 file");
            (void) editor.ok("history.undo");
            CHECK_FALSE(std::filesystem::exists(assets / "Level"));
            (void) editor.ok("history.redo");
            CHECK(std::filesystem::is_directory(assets / "Level" / "sounds" / "steps"));
        }
        SUBCASE("an empty folder alone is made") {
            const std::array<std::string, 1> drop = {dropped_path(outside.path() / "Later")};
            panel.import_files(editor.context(), drop);
            REQUIRE(panel.importing());
            finish_import(editor, panel);
            CHECK(std::filesystem::is_directory(assets / "Later"));
            REQUIRE(editor.context().undo().size() == steps + 1);
            CHECK(editor.context().undo().entries().back()->label == "Create folder 'assets://Later'");
            (void) editor.ok("history.undo");
            CHECK_FALSE(std::filesystem::exists(assets / "Later"));
        }
    }

    TEST_CASE("asset_browser_panel - a folder's row offers Rename, Cut, Duplicate and Delete, "
              "and Enter on it goes in") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("scene.save");
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        frames(scope, panel, editor, 2);
        const std::optional<usize> scenes = listed_row("scenes");
        REQUIRE(scenes.has_value());
        right_click(editor, panel, scope, *scenes);
        CHECK(menu_labels() == std::vector<std::string>{
          "Rename F2", "Cut Ctrl+X", "Duplicate Ctrl+D", REVEAL_LABEL,
          "Copy Path", "Copy Relative Path", "Copy UUID", "Delete Del",
        });
        ImGui::ClosePopupsExceptModals();
        frames(scope, panel, editor, 2);
        CHECK(menu_labels().empty());
        click(editor, panel, scope, *scenes);
        CHECK(panel.selected_path() == "assets://scenes");
        CHECK(panel.import_folder(editor.context()).empty());
        ImGui::GetIO().AddKeyEvent(ImGuiKey_Enter, true);
        draw_frame(scope, panel, editor);
        ImGui::GetIO().AddKeyEvent(ImGuiKey_Enter, false);
        frames(scope, panel, editor, 2);
        CHECK(panel.import_folder(editor.context()) == "scenes");
        CHECK(listed_row("test.scene.json").has_value());
    }

    TEST_CASE("asset_browser_panel - the filter searches the open folder and everything below it") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("scene.save");
        const std::filesystem::path assets = editor.project_directory() / "assets";
        for (const std::string_view path : {"cell.png", "textures/cell.png", "textures/ui/cell.png"}) {
            (void) editor_test::write_tiny_png(assets / path);
            (void) editor.ok("asset.import", core::json::object({{"source", path}}));
        }
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        frames(scope, panel, editor, 2);
        // From the top: every one, by its path, and no folders.
        type_filter(editor, panel, scope, "cell");
        CHECK(panel.rows_drawn() == 3);
        CHECK(listed_row("cell.png").has_value());
        CHECK(listed_row("textures/cell.png").has_value());
        CHECK(listed_row("textures/ui/cell.png").has_value());
        // With a folder open: those in it and below it, by their paths from there.
        open_folder(editor, panel, scope, "textures");
        CHECK(panel.filter() == "cell");
        CHECK(panel.rows_drawn() == 2);
        CHECK(listed_row("cell.png").has_value());
        CHECK(listed_row("ui/cell.png").has_value());
        // The folder's own path is not searched: it is the same for every row.
        ImGui::ClearActiveID();
        frames(scope, panel, editor, 2);
        type_filter(editor, panel, scope, "textures");
        CHECK(panel.rows_drawn() == 0);
        // The empty state stands beside the tree.
        REQUIRE(record().find(asset_browser_panel::NO_MATCH_KEY) != nullptr);
        CHECK(record().text_of(*record().find(asset_browser_panel::NO_MATCH_KEY)) ==
              "No assets in textures match the filter");
        CHECK(tree_names() == std::vector<std::string>{"assets", "prefabs", "scenes", "textures"});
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
              "prefabs/Player.prefab.json"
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
              "\xC3\x89" "cran.png"
            ));
        }
    }

    TEST_CASE("regression - code sweep F530 a draw with nothing changed does not build the rows again") {
        // Every draw copied every record, made each row's path and uuid and sorted the rows: several allocations per
        // asset on every frame. A draw with nothing changed now builds nothing: fewer allocations than assets.
        constexpr usize ASSET_COUNT = 64;
        editor_test::headless_editor editor = {};
        const std::filesystem::path folder = editor.project_directory() / "assets" / "a_folder_of_textures";
        for (usize index = 0; index < ASSET_COUNT; ++index) {
            (void) editor_test::write_tiny_png(folder / std::format("a_name_past_the_small_string_{:02}.png", index));
        }
        assets::asset_database *database = editor.context().asset_database();
        REQUIRE(database != nullptr);
        CONJURE_REQUIRE_OK(database->scan());
        SUBCASE("as a list") {
            editor.context().user_settings().assetsView = assets_view::LIST;
        }
        SUBCASE("as tiles") {
            editor.context().user_settings().assetsView = assets_view::TILES;
        }
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        // The pointer away from the panel: no row's tooltip.
        scope.set_mouse(math::vec2(1100.0f, 700.0f), false);
        frames(scope, panel, editor, 3);
        REQUIRE(panel.rows_drawn() > 0);
        const auto allocations_of_a_draw = [&] {
            const testing::allocation_scope counted = {};
            draw_frame(scope, panel, editor);
            return counted.allocation_count();
        };
        core::jobs::job_system *jobs = editor.context().engine_context().jobs;
        REQUIRE(jobs != nullptr);
        {
            // The counter counts every thread, so the listing of the disk's folders is held (asset_folders.h).
            const held_workers held(editor);
            draw_frame(scope, panel, editor);
            CHECK(allocations_of_a_draw() < ASSET_COUNT);
            // The control, in the same run: a record moved, so the next draw builds the rows (at least one allocation
            // per asset: records() copies each path), and the draw after it is steady again.
            const std::optional<assets::asset_id> moved =
              database->find_by_path("assets://a_folder_of_textures/a_name_past_the_small_string_00.png");
            REQUIRE(moved.has_value());
            CONJURE_REQUIRE_OK(database->move_asset(*moved, "assets://a_folder_of_textures/moved.png"));
            CHECK(allocations_of_a_draw() >= ASSET_COUNT);
            CHECK(allocations_of_a_draw() < ASSET_COUNT);
        }
        // A draw that takes over a listing with the same folders builds nothing either.
        jobs->wait_idle();
        draw_frame(scope, panel, editor);
        editor.context().note_asset_folders_changed();
        draw_frame(scope, panel, editor);
        jobs->wait_idle();
        const held_workers held(editor);
        CHECK(allocations_of_a_draw() < ASSET_COUNT);
    }

    TEST_CASE("asset_browser_panel - an import, a move, a delete, its undo and a lost source show on the next draw") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("scene.save");
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        frames(scope, panel, editor, 2);
        REQUIRE(panel.rows_drawn() == 2);
        // The top's assets come after its folders, prefabs and scenes.
        const auto last_row = [] {
            const std::vector<kit::record_item> rows = items_of(kit::widget_kind::TABLE_ROW);
            REQUIRE_FALSE(rows.empty());
            return std::string(record().text_of(rows.back()));
        };
        (void) editor_test::write_tiny_png(editor.project_directory() / "assets" / "one.png");
        (void) editor.ok("asset.import", core::json::object({{"source", "one.png"}}));
        draw_frame(scope, panel, editor);
        CHECK(panel.rows_drawn() == 3);
        CHECK(last_row().starts_with("one.png"));
        // Moved by the database, as hot reload rebinds a source moved outside the editor.
        assets::asset_database *database = editor.context().asset_database();
        REQUIRE(database != nullptr);
        const std::string uuid = uuid_of(editor, "one.png");
        const std::optional<assets::asset_id> id = core::uuid::parse(uuid);
        REQUIRE(id.has_value());
        CONJURE_REQUIRE_OK(database->move_asset(*id, "assets://renamed.png"));
        draw_frame(scope, panel, editor);
        CHECK(last_row().starts_with("renamed.png"));
        (void) editor.ok("asset.delete", core::json::object({{"asset", uuid}}));
        draw_frame(scope, panel, editor);
        CHECK(panel.rows_drawn() == 2);
        CHECK(last_row().starts_with("scenes"));
        (void) editor.ok("history.undo");
        draw_frame(scope, panel, editor);
        CHECK(panel.rows_drawn() == 3);
        CHECK(last_row().starts_with("renamed.png"));
        CHECK(last_row().ends_with("OK"));
        // The source deleted behind the editor's back, and a scan: its status changes.
        std::error_code removed = {};
        REQUIRE(std::filesystem::remove(editor.project_directory() / "assets" / "renamed.png", removed));
        CONJURE_REQUIRE_OK(database->scan());
        draw_frame(scope, panel, editor);
        CHECK(last_row().starts_with("renamed.png"));
        CHECK(last_row().ends_with("Missing source"));
    }

    TEST_CASE("asset_browser_panel - a type removed or registered without a record change shows on the next draw") {
        // A module that unloads or loads removes or registers asset types and changes no record, so the database's
        // revision stays; a row's Type is its type's title while the type is registered, its importer's otherwise.
        editor_test::headless_editor editor = {};
        const testing::temp_directory outside("types");
        CONJURE_REQUIRE_OK(outside.write_text("blank.ui.json", BLANK_UI_DOCUMENT));
        const std::filesystem::path source = outside.file("blank.ui.json");
        (void) editor.ok("asset.import", core::json::object({{"source", dropped_path(source)}}));
        assets::asset_manager *manager = editor.context().assets();
        assets::asset_database *database = editor.context().asset_database();
        REQUIRE(manager != nullptr);
        REQUIRE(database != nullptr);
        assets::asset_type_registry &types = manager->types();
        const assets::asset_type_id document = assets::make_asset_type_id(conjure::ui::UI_DOCUMENT_TYPE_NAME);
        REQUIRE(types.find(document) != nullptr);
        REQUIRE_FALSE(types.is_in_use(document));
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        frames(scope, panel, editor, 2);
        const usize row = row_of(editor, panel, scope, "blank.ui.json");
        const auto row_text = [row] {
            const std::vector<kit::record_item> rows = items_of(kit::widget_kind::TABLE_ROW);
            REQUIRE(row < rows.size());
            return std::string(record().text_of(rows[row]));
        };
        CHECK(row_text().find("Document") != std::string::npos);
        CHECK(row_text().find("Document importer") == std::string::npos);
        const u64 revision = database->revision();
        // The registry is this case's headless_editor's: a REQUIRE failing before the type is registered again
        // leaves nothing missing for other cases.
        // The type goes, as with the module that brought it: the row names the importer.
        CONJURE_REQUIRE_OK(types.unregister_type(document));
        draw_frame(scope, panel, editor);
        CHECK(database->revision() == revision);
        CHECK(row_text().find("Document importer") != std::string::npos);
        // It comes back, as with the module loaded again.
        assets::asset_type_desc again = {};
        again.id = document;
        again.name = std::string(conjure::ui::UI_DOCUMENT_TYPE_NAME);
        CONJURE_REQUIRE_OK(types.register_type(std::move(again)));
        draw_frame(scope, panel, editor);
        CHECK(database->revision() == revision);
        CHECK(row_text().find("Document") != std::string::npos);
        CHECK(row_text().find("Document importer") == std::string::npos);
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

    TEST_CASE("asset_browser_panel - files dropped on the panel are imported, a drop anywhere else does nothing") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("scene.save");
        const testing::temp_directory outside("drop");
        const std::filesystem::path away = editor_test::write_tiny_png(outside.path() / "away.png");
        const std::filesystem::path here = editor_test::write_tiny_png(outside.path() / "dropped here.png");
        const std::filesystem::path assets = editor.project_directory() / "assets";
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        frames(scope, panel, editor, 2);
        const std::array<std::string, 1> awayDrop = {dropped_path(away)};
        // Dropped outside the panel's window (900 x 500 at the origin): nothing is imported.
        scope.set_mouse(math::vec2(1100.0f, 700.0f), false);
        frames(scope, panel, editor, 2);
        panel.offer_drop(awayDrop);
        draw_frame(scope, panel, editor);
        CHECK_FALSE(std::filesystem::exists(assets / "away.png"));
        // The drop was forgotten: the pointer coming over the panel afterwards imports nothing.
        scope.set_mouse(math::vec2(450.0f, 300.0f), false);
        frames(scope, panel, editor, 2);
        CHECK_FALSE(std::filesystem::exists(assets / "away.png"));
        // Dropped on the panel: imported as a typed path is, the space in its name and all.
        const std::array<std::string, 1> hereDrop = {dropped_path(here)};
        panel.offer_drop(hereDrop);
        draw_frame(scope, panel, editor);
        CHECK(std::filesystem::is_regular_file(assets / "dropped here.png"));
        CHECK(editor.ok("asset.info", core::json::object({{"asset", "dropped here.png"}})).root()["uuid"].is_string());
        frames(scope, panel, editor, 2);
        CHECK(panel.rows_drawn() == 3);
    }

    TEST_CASE("asset_browser_panel - a dropped folder imports its files under its name as one undo step") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("scene.save");
        const testing::temp_directory outside("drop");
        (void) editor_test::write_tiny_png(outside.path() / "Sprites" / "hero.png");
        (void) editor_test::write_tiny_png(outside.path() / "Sprites" / "enemies" / "slime one.png");
        // A sidecar from another project stays behind: the import writes the copy's own. So do hidden names and the
        // system's litter.
        REQUIRE(outside.write_text("Sprites/hero.png.meta", "{}").has_value());
        REQUIRE(outside.write_text("Sprites/.git/HEAD", "ref").has_value());
        REQUIRE(outside.write_text("Sprites/Thumbs.db", "x").has_value());
        const std::filesystem::path assets = editor.project_directory() / "assets";
        asset_browser_panel panel = {};
        const testing::log_capture logs;
        // A folder inside the project's assets imports its files where they are, not as copies under its name.
        (void) editor_test::write_tiny_png(assets / "Kept" / "kept.png");
        const std::array<std::string, 1> inside = {dropped_path(assets / "Kept")};
        panel.import_files(editor.context(), inside);
        finish_import(editor, panel);
        CHECK_FALSE(uuid_of(editor, "Kept/kept.png").empty());
        CHECK_FALSE(std::filesystem::exists(assets / "Kept" / "Kept"));
        const usize steps = editor.context().undo().size();
        const std::array<std::string, 1> drop = {dropped_path(outside.path() / "Sprites")};
        panel.import_files(editor.context(), drop);
        CHECK_FALSE(panel.has_pending_import());
        // Over frames: nothing is copied before the import's frames ran.
        CHECK(panel.importing());
        CHECK_FALSE(std::filesystem::exists(assets / "Sprites" / "hero.png"));
        finish_import(editor, panel);
        // Had the sidecar gone with them, its import would have been refused: the copy's own .meta holds its name.
        CHECK_FALSE(logs.contains(core::log_level::WARN, "hero.png.meta"));
        CHECK_FALSE(logs.contains(core::log_level::WARN, "Thumbs.db"));
        CHECK_FALSE(std::filesystem::exists(assets / "Sprites" / "Thumbs.db"));
        CHECK_FALSE(std::filesystem::exists(assets / "Sprites" / ".git"));
        CHECK(std::filesystem::is_regular_file(assets / "Sprites" / "hero.png"));
        CHECK(std::filesystem::is_regular_file(assets / "Sprites" / "enemies" / "slime one.png"));
        CHECK_FALSE(uuid_of(editor, "Sprites/enemies/slime one.png").empty());
        CHECK_FALSE(uuid_of(editor, "Sprites/hero.png").empty());
        // One step: one undo takes the whole folder back, the folders it made included.
        REQUIRE(editor.context().undo().size() == steps + 1);
        CHECK(editor.context().undo().entries().back()->label == "Import 2 files");
        (void) editor.ok("history.undo");
        CHECK_FALSE(std::filesystem::exists(assets / "Sprites"));
    }

    TEST_CASE("asset_browser_panel - a dropped file whose name is taken is refused, and the rest of the drop imports") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("scene.save");
        const std::filesystem::path assets = editor.project_directory() / "assets";
        (void) editor_test::write_tiny_png(assets / "one.png");
        (void) editor.ok("asset.import", core::json::object({{"source", "one.png"}}));
        const std::string uuid = uuid_of(editor, "one.png");
        const testing::temp_directory outside("drop");
        const std::filesystem::path taken = outside.write_file("one.png", "not the project's one.png");
        const std::filesystem::path fresh = editor_test::write_tiny_png(outside.path() / "two.png");
        asset_browser_panel panel = {};
        const testing::log_capture logs;
        // Two files: two.png imports and one.png is left out, never overwritten.
        const std::array<std::string, 2> drop = {dropped_path(taken), dropped_path(fresh)};
        panel.import_files(editor.context(), drop);
        REQUIRE(panel.has_pending_import());
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        frames(scope, panel, editor, 4);
        const auto &title = CONJURE_REQUIRE_NOT_NULL(record().find(asset_browser_panel::IMPORT_DIALOG_KEY));
        CHECK(record().text_of(title) == "Import Files");
        const std::string size = core::str::format_short_bytes(editor_test::tiny_png_bytes().size());
        CHECK(says(std::format("The following file ({}) will be copied to assets:", size)));
        CHECK(says("two.png"));
        CHECK(says("Will Not Be Imported"));
        CHECK(says("one.png   This name is already taken"));
        CHECK(button_text("confirm") == "Import");
        CHECK_FALSE(std::filesystem::exists(assets / "two.png"));
        REQUIRE(ImGui::GetCurrentContext()->NavId == CONJURE_REQUIRE_NOT_NULL(record().find("confirm")).id);
        ImGui::GetIO().AddKeyEvent(ImGuiKey_Enter, true);
        draw_frame(scope, panel, editor);
        ImGui::GetIO().AddKeyEvent(ImGuiKey_Enter, false);
        frames(scope, panel, editor, 2);
        CHECK_FALSE(panel.has_pending_import());
        finish_import(editor, panel);
        CHECK(logs.contains(core::log_level::WARN, "already exist"));
        CHECK(std::filesystem::file_size(assets / "one.png") == editor_test::tiny_png_bytes().size());
        CHECK(uuid_of(editor, "one.png") == uuid);
        CHECK(std::filesystem::is_regular_file(assets / "two.png"));
        // One file alone: the same refusal.
        const u32 warnings = logs.count(core::log_level::WARN);
        const std::array<std::string, 1> alone = {dropped_path(taken)};
        panel.import_files(editor.context(), alone);
        CHECK(logs.count(core::log_level::WARN) > warnings);
        CHECK(std::filesystem::file_size(assets / "one.png") == editor_test::tiny_png_bytes().size());
    }

    TEST_CASE("asset_browser_panel - a drop of more than 200 files asks once, with names and size, before importing") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("scene.save");
        const testing::temp_directory outside("drop");
        constexpr usize FILES = asset_browser_panel::IMPORT_QUESTION_THRESHOLD + 1;
        write_text_files(outside, FILES);
        const std::filesystem::path assets = editor.project_directory() / "assets";
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        frames(scope, panel, editor, 2);
        // Two folders in one drop: one question for all their files, and nothing imported before the answer.
        const std::array<std::string, 2> drop = {
          dropped_path(outside.path() / "first"),
          dropped_path(outside.path() / "second"),
        };
        panel.import_files(editor.context(), drop);
        REQUIRE(panel.has_pending_import());
        CHECK_FALSE(std::filesystem::exists(assets / "first"));
        frames(scope, panel, editor, 2);
        const kit::record_item *dialog = record().find(asset_browser_panel::IMPORT_DIALOG_KEY);
        REQUIRE(dialog != nullptr);
        CHECK(dialog->kind == kit::widget_kind::DIALOG);
        CHECK(record().text_of(*dialog) == "Import Files");
        // Each file holds one byte.
        const std::string size = core::str::format_short_bytes(FILES);
        CHECK(says(std::format("The following files ({}) will be copied to assets:", size)));
        CHECK(says("file000.txt"));
        CHECK(says("file001.txt"));
        CHECK_FALSE(says("Will Not Be Imported"));
        const kit::record_item *confirm = record().find("confirm");
        REQUIRE(confirm != nullptr);
        CHECK(record().text_of(*confirm) == "Import");
        const kit::record_item *cancel = record().find("cancel");
        REQUIRE(cancel != nullptr);
        // Cancel imports nothing, and the question does not come back.
        ImGui::ActivateItemByID(cancel->id);
        frames(scope, panel, editor, 3);
        editor.pump(2);
        CHECK_FALSE(panel.has_pending_import());
        CHECK_FALSE(panel.importing());
        CHECK(record().find(asset_browser_panel::IMPORT_DIALOG_KEY) == nullptr);
        CHECK_FALSE(std::filesystem::exists(assets / "first"));
        CHECK_FALSE(std::filesystem::exists(assets / "second"));
    }

    TEST_CASE("asset_browser_panel - a drop names a folder it leaves out, and a destination only for copies") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("scene.save");
        const auto assets = editor.project_directory() / "assets";
        const auto inPlace = editor_test::write_tiny_png(assets / "room/grid.png");
        (void) editor_test::write_tiny_png(assets / "art/old.png");
        (void) editor.ok("asset.import", core::json::object({{"source", "art/old.png"}}));
        const testing::temp_directory outside("drop");
        const auto skipped = editor_test::write_tiny_png(outside.path() / "C# art/a.png");
        std::vector<std::string> drop = {dropped_path(inPlace), dropped_path(skipped.parent_path())};
        bool copies = false;
        SUBCASE("only the in-place file") {}
        SUBCASE("also a copy") {
            drop.push_back(dropped_path(editor_test::write_tiny_png(outside.path() / "more.png")));
            copies = true;
        }
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        frames(scope, panel, editor, 2);
        open_folder(editor, panel, scope, "art");
        panel.import_files(editor.context(), drop);
        REQUIRE(panel.has_pending_import());
        frames(scope, panel, editor, 3);
        const auto &title = CONJURE_REQUIRE_NOT_NULL(record().find(asset_browser_panel::IMPORT_DIALOG_KEY));
        CHECK(record().text_of(title) == "Import Files");
        CHECK(says("grid.png"));
        CHECK(says("more.png") == copies);
        CHECK(label_holds(" will be copied to art:") == copies);
        CHECK(says("1 of them stays where it is.") == copies);
        CHECK(label_holds("The following file (") == !copies);
        CHECK(label_holds(" will be imported where it is:") == !copies);
        CHECK(says("Will Not Be Imported"));
        CHECK(says("C# art   A path cannot contain '#'"));
        CHECK_FALSE(std::filesystem::exists(assets / "art/more.png"));
    }

    TEST_CASE("asset_browser_panel - a mixed drop names the skipped file and Escape leaves the project alone") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("scene.save");
        const testing::temp_directory outside("drop");
        constexpr usize FILES = asset_browser_panel::IMPORT_QUESTION_THRESHOLD + 1;
        write_text_files(outside, FILES);
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        frames(scope, panel, editor, 2);
        const std::array<std::string, 3> drop = {
            dropped_path(outside.path() / "first"),
            dropped_path(outside.path() / "second"),
            dropped_path(outside.path() / "absent.png"),
        };
        panel.import_files(editor.context(), drop);
        frames(scope, panel, editor, 3);
        const auto &title = CONJURE_REQUIRE_NOT_NULL(record().find(asset_browser_panel::IMPORT_DIALOG_KEY));
        CHECK(record().text_of(title) == "Import Files");
        const std::string size = core::str::format_short_bytes(FILES);
        CHECK(says(std::format("The following files ({}) will be copied to assets:", size)));
        CHECK(says("Will Not Be Imported"));
        CHECK(says("absent.png   Not a file or folder"));
        CHECK(editor_test::title_sign(asset_browser_panel::IMPORT_DIALOG_KEY) == kit::colour_token::CLEAR);
        CHECK(record().text_of(CONJURE_REQUIRE_NOT_NULL(record().find("confirm"))) == "Import");
        CHECK(record().text_of(CONJURE_REQUIRE_NOT_NULL(record().find("cancel"))) == "Cancel");
        ImGui::GetIO().AddKeyEvent(ImGuiKey_Escape, true);
        draw_frame(scope, panel, editor);
        ImGui::GetIO().AddKeyEvent(ImGuiKey_Escape, false);
        frames(scope, panel, editor, 2);
        CHECK_FALSE(panel.has_pending_import());
        CHECK_FALSE(panel.importing());
        CHECK_FALSE(std::filesystem::exists(editor.project_directory() / "assets/first"));
    }

    TEST_CASE("asset_browser_panel - every file of a large drop can be read in its question") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("scene.save");
        const testing::temp_directory outside("drop");
        constexpr usize FILES = 601;
        write_text_files(outside, FILES);
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        frames(scope, panel, editor, 2);
        const std::array<std::string, 2> drop = {
          dropped_path(outside.path() / "first"),
          dropped_path(outside.path() / "second"),
        };
        panel.import_files(editor.context(), drop);
        REQUIRE(panel.has_pending_import());
        frames(scope, panel, editor, 3);
        REQUIRE(label_holds("file000.txt"));
        CHECK_FALSE(label_holds("file600.txt"));
        scope.set_mouse(CONJURE_REQUIRE_NOT_NULL(record().find("content")).bounds.centre(), false);
        frames(scope, panel, editor, 2);
        ImGui::GetIO().AddMouseWheelEvent(0.0f, -static_cast<f32>(FILES));
        frames(scope, panel, editor, 3);
        CHECK_FALSE(label_holds("file000.txt"));
        CHECK(label_holds("file600.txt"));
        ImGui::ActivateItemByID(CONJURE_REQUIRE_NOT_NULL(record().find("cancel")).id);
        frames(scope, panel, editor, 3);
        CHECK_FALSE(panel.has_pending_import());
    }

    TEST_CASE("asset_browser_panel - Import in the question imports the drop it showed, under a progress dialog") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("scene.save");
        const testing::temp_directory outside("drop");
        constexpr usize FILES = asset_browser_panel::IMPORT_QUESTION_THRESHOLD + 1;
        write_text_files(outside, FILES);
        const std::filesystem::path assets = editor.project_directory() / "assets";
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        frames(scope, panel, editor, 2);
        const usize steps = editor.context().undo().size();
        const std::array<std::string, 2> drop = {
          dropped_path(outside.path() / "first"),
          dropped_path(outside.path() / "second"),
        };
        panel.import_files(editor.context(), drop);
        REQUIRE(panel.has_pending_import());
        frames(scope, panel, editor, 2);
        // A file added after the question came up is not imported: Import takes the plan it showed.
        REQUIRE(outside.write_text("first/late.txt", "late").has_value());
        const kit::record_item *confirm = record().find("confirm");
        REQUIRE(confirm != nullptr);
        ImGui::ActivateItemByID(confirm->id);
        frames(scope, panel, editor, 2);
        CHECK_FALSE(panel.has_pending_import());
        CHECK(record().find(asset_browser_panel::IMPORT_DIALOG_KEY) == nullptr);
        // The progress dialog, opened at the panel's own level, with its count and Cancel only.
        REQUIRE(panel.importing());
        const kit::record_item *progress = record().find(asset_browser_panel::PROGRESS_DIALOG_KEY);
        REQUIRE(progress != nullptr);
        CHECK(record().text_of(*progress) == "Copying Files");
        CHECK(progress_label() == std::format("0 of {}", FILES));
        CHECK(record().count(kit::widget_kind::PROGRESS) == 1);
        REQUIRE(record().find("cancel") != nullptr);
        CHECK(record().find("confirm") == nullptr);
        // Frames go on while the files go in, and the count goes up with them.
        usize seen = 0;
        std::string seenLabel = {};
        REQUIRE(editor_test::pump_until(editor, [&] {
            draw_frame(scope, panel, editor);
            const usize done = panel.import_progress().first;
            if (done > seen) {
                seen = done;
                seenLabel = progress_label();
            }
            return !panel.importing();
        }));
        CHECK(seen > 0);
        CHECK(seenLabel == std::format("{} of {}", seen, FILES));
        frames(scope, panel, editor, 2);
        CHECK(record().find(asset_browser_panel::PROGRESS_DIALOG_KEY) == nullptr);
        CHECK(std::filesystem::is_regular_file(assets / "first" / "file000.txt"));
        CHECK(std::filesystem::is_regular_file(assets / "second" / std::format("file{:03}.txt", FILES - 1)));
        CHECK_FALSE(std::filesystem::exists(assets / "first" / "late.txt"));
        REQUIRE(editor.context().undo().size() == steps + 1);
        CHECK(editor.context().undo().entries().back()->label == std::format("Import {} files", FILES));
    }

    TEST_CASE("asset_browser_panel - Cancel in the progress dialog takes back everything the drop did") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("scene.save");
        const testing::temp_directory outside("drop");
        write_text_files(outside, 6);
        const std::filesystem::path assets = editor.project_directory() / "assets";
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        frames(scope, panel, editor, 2);
        const usize steps = editor.context().undo().size();
        const std::array<std::string, 1> drop = {dropped_path(outside.path() / "first")};
        panel.import_files(editor.context(), drop);
        frames(scope, panel, editor, 2);
        // The import's first frame makes the folder and copies nothing yet.
        editor.pump();
        REQUIRE(panel.importing());
        CHECK(std::filesystem::is_directory(assets / "first"));
        const kit::record_item *cancel = record().find("cancel");
        REQUIRE(cancel != nullptr);
        CHECK(record().text_of(*cancel) == "Cancel");
        ImGui::ActivateItemByID(cancel->id);
        // As in the editor: the frame tasks run between any two draws, and a person still sees the sentence.
        bool said = false;
        for (int frame = 0; frame < 4; ++frame) {
            draw_frame(scope, panel, editor);
            said = said || label_holds("Cancelling: the files are being taken back.");
            editor.pump();
        }
        CHECK(said);
        finish_import(editor, panel);
        frames(scope, panel, editor, 2);
        CHECK(record().find(asset_browser_panel::PROGRESS_DIALOG_KEY) == nullptr);
        CHECK_FALSE(std::filesystem::exists(assets / "first"));
        CHECK(editor.context().undo().size() == steps);
    }

    TEST_CASE("asset_browser_panel - focused Enter and Escape take back an active drop") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("scene.save");
        const testing::temp_directory outside("drop");
        write_text_files(outside, 6);
        const auto folder = editor.project_directory() / "assets" / "first";
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        ImGuiIO &io = ImGui::GetIO();
        io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        frames(scope, panel, editor, 2);
        const usize steps = editor.context().undo().size();
        const std::array<std::string, 1> drop = {dropped_path(outside.path() / "first")};
        panel.import_files(editor.context(), drop);
        frames(scope, panel, editor, 3);
        editor.pump();
        REQUIRE(panel.importing());
        REQUIRE(std::filesystem::is_directory(folder));
        const auto &imgui = *ImGui::GetCurrentContext();
        const auto cancel = CONJURE_REQUIRE_NOT_NULL(record().find("cancel")).id;
        REQUIRE(imgui.NavId == cancel);
        const auto press = [&](ImGuiKey key) {
            io.AddKeyEvent(key, true);
            draw_frame(scope, panel, editor);
            io.AddKeyEvent(key, false);
            draw_frame(scope, panel, editor);
        };
        SUBCASE("Enter") {
            if (!imgui.NavCursorVisible) {
                press(ImGuiKey_Tab);
                REQUIRE(imgui.NavId == cancel);
                REQUIRE(imgui.NavCursorVisible);
            }
            press(ImGuiKey_Enter);
        }
        SUBCASE("Escape") {
            press(ImGuiKey_Escape);
        }
        CHECK(label_holds("Cancelling: the files are being taken back."));
        finish_import(editor, panel);
        frames(scope, panel, editor, 2);
        CHECK(record().find(asset_browser_panel::PROGRESS_DIALOG_KEY) == nullptr);
        CHECK_FALSE(std::filesystem::exists(folder));
        CHECK(editor.context().undo().size() == steps);
    }

    TEST_CASE("asset_browser_panel - a drop with nothing to import says so once, at INFO") {
        editor_test::headless_editor editor = {};
        const testing::temp_directory outside("drop");
        // Two hidden files: neither a file nor a folder of the drop is taken.
        REQUIRE(outside.write_text(".hidden", "x").has_value());
        REQUIRE(outside.write_text("Thumbs.db", "x").has_value());
        asset_browser_panel panel = {};
        const editor_test::info_log_scope infoLines = {};
        const testing::log_capture logs;
        const std::array<std::string, 2> drop = {
          dropped_path(outside.path() / ".hidden"),
          dropped_path(outside.path() / "Thumbs.db"),
        };
        panel.import_files(editor.context(), drop);
        CHECK_FALSE(panel.importing());
        CHECK(logs.contains(core::log_level::INFO, "The drop holds no files to import."));
        CHECK(logs.count(core::log_level::WARN) == 0);
    }

    TEST_CASE("asset_browser_panel - a folder already in the project's assets is imported, not copied, and says so") {
        editor_test::headless_editor editor = {};
        const std::filesystem::path assets = editor.project_directory() / "assets";
        (void) editor_test::write_tiny_png(assets / "Here" / "one.png");
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        frames(scope, panel, editor, 2);
        const std::array<std::string, 1> drop = {dropped_path(assets / "Here")};
        panel.import_files(editor.context(), drop);
        frames(scope, panel, editor, 2);
        const auto &title = CONJURE_REQUIRE_NOT_NULL(record().find(asset_browser_panel::PROGRESS_DIALOG_KEY));
        CHECK(record().text_of(title) == "Importing Assets");
        CHECK_FALSE(label_holds("Copying"));
        finish_import(editor, panel);
    }

    TEST_CASE("asset_browser_panel - a folder with a glTF, its .bin and a texture imports them all, the .bin kept") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("scene.save");
        const testing::temp_directory outside("drop");
        REQUIRE(outside.write_text("Robot/scene.gltf", EXTERNAL_TRIANGLE_GLTF).has_value());
        REQUIRE(write_bytes(outside.path() / "Robot" / "scene.bin", triangle_buffer()));
        (void) editor_test::write_tiny_png(outside.path() / "Robot" / "textures" / "albedo.png");
        const std::filesystem::path assets = editor.project_directory() / "assets";
        asset_browser_panel panel = {};
        const testing::log_capture logs;
        const usize steps = editor.context().undo().size();
        const std::array<std::string, 1> drop = {dropped_path(outside.path() / "Robot")};
        panel.import_files(editor.context(), drop);
        finish_import(editor, panel);
        CHECK_FALSE(logs.contains(core::log_level::WARN, "asset.import"));
        const core::json::document model = editor.ok("asset.info", core::json::object({{"asset", "Robot/scene.gltf"}}));
        CHECK(model.root()["importer"].as_string() == "conjure.renderer.gltf");
        CHECK(model.root()["status"].as_string() == "OK");
        const core::json::document bin = editor.ok("asset.info", core::json::object({{"asset", "Robot/scene.bin"}}));
        CHECK(bin.root()["status"].as_string() == "NO_IMPORTER");
        const core::json::document texture =
          editor.ok("asset.info", core::json::object({{"asset", "Robot/textures/albedo.png"}}));
        CHECK(texture.root()["status"].as_string() == "OK");
        REQUIRE(editor.context().undo().size() == steps + 1);
        CHECK(editor.context().undo().entries().back()->label == "Import 3 files");
        const std::string uuid = std::string(model.root()["uuid"].as_string());
        (void) editor.ok("history.undo");
        CHECK_FALSE(std::filesystem::exists(assets / "Robot"));
        (void) editor.ok("history.redo");
        CHECK(uuid_of(editor, "Robot/scene.gltf") == uuid);
        CHECK(std::filesystem::is_regular_file(assets / "Robot" / "scene.bin"));
    }

    TEST_CASE("asset_browser_panel - a file no importer reads is kept from a folder, and refused dropped alone") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("scene.save");
        const testing::temp_directory outside("drop");
        REQUIRE(outside.write_text("Docs/readme.txt", "read me").has_value());
        REQUIRE(outside.write_text("alone.txt", "alone").has_value());
        const std::filesystem::path assets = editor.project_directory() / "assets";
        asset_browser_panel panel = {};
        const testing::log_capture logs;
        const std::array<std::string, 1> folder = {dropped_path(outside.path() / "Docs")};
        panel.import_files(editor.context(), folder);
        finish_import(editor, panel);
        CHECK(std::filesystem::is_regular_file(assets / "Docs" / "readme.txt"));
        const core::json::document readme =
          editor.ok("asset.info", core::json::object({{"asset", "Docs/readme.txt"}}));
        CHECK(readme.root()["status"].as_string() == "NO_IMPORTER");
        CHECK(logs.count(core::log_level::WARN) == 0);
        // Alone, it is refused as a typed path is, and nothing stays.
        const std::array<std::string, 1> alone = {dropped_path(outside.path() / "alone.txt")};
        panel.import_files(editor.context(), alone);
        CHECK_FALSE(panel.importing());
        CHECK(logs.count(core::log_level::WARN) > 0);
        CHECK_FALSE(std::filesystem::exists(assets / "alone.txt"));
    }

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    TEST_CASE("asset_browser_panel - Rename asks about scripts with the old path, and updates them only when told to") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("scene.save");
        const auto assets = editor.project_directory() / "assets";
        (void) editor_test::write_tiny_png(assets / "old.png");
        (void) editor.ok("asset.import", core::json::object({{"source", "old.png"}}));
        const auto script_with = [](std::string_view name) {
            std::string text = "class Loader { void Load() {\n";
            for (int i = 0; i < 7; ++i) {
                text += std::format("AssetRef<Texture>.Find(\"{}\");\n", name);
            }
            return text + "} }\n";
        };
        // A path that is put together can't be changed for the person.
        const std::string built =
          "class Builder { void Load(string end) {\nAssetRef<Texture>.Find(\"old.png\" + end);\n} }\n";
        const auto add_script = [&](const std::string &name, const std::string &text) {
            std::ofstream(assets / name, std::ios::binary) << text;
            (void) editor.ok("asset.import", core::json::object({{"source", name}}));
        };
        bool follows = true;
        bool byHand = false;
        std::string_view answer = {};
        // Each answer below each kind of script: of two rows of subcases a run would enter only one.
        const auto choose_answer = [&answer] {
            SUBCASE("Enter takes the first button") {
                answer = "enter";
            }
            SUBCASE("Rename Anyway leaves the scripts as they are") {
                answer = "anyway";
            }
            SUBCASE("Escape cancels") {
                answer = "escape";
            }
        };
        SUBCASE("a path that can follow") {
            choose_answer();
        }
        SUBCASE("also one to change by hand") {
            byHand = true;
            choose_answer();
        }
        SUBCASE("only one to change by hand") {
            follows = false;
            byHand = true;
            choose_answer();
        }
        REQUIRE_FALSE(answer.empty());
        if (follows) {
            add_script("Loader.cs", script_with("old.png"));
        }
        if (byHand) {
            add_script("Builder.cs", built);
        }
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        auto &io = ImGui::GetIO();
        io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        const auto press = [&](ImGuiKey key) {
            io.AddKeyEvent(key, true);
            draw_frame(scope, panel, editor);
            io.AddKeyEvent(key, false);
            frames(scope, panel, editor, 5);
        };
        frames(scope, panel, editor, 3);
        click_asset_menu(editor, panel, scope, row_of(editor, panel, scope, "old.png"), "move_rename");
        frames(scope, panel, editor, 3);
        REQUIRE(record().find("##asset_stem") != nullptr);
        io.AddKeyEvent(ImGuiMod_Ctrl, true);
        press(ImGuiKey_A);
        io.AddKeyEvent(ImGuiMod_Ctrl, false);
        draw_frame(scope, panel, editor);
        io.AddInputCharactersUTF8("new");
        frames(scope, panel, editor, 2);
        press(ImGuiKey_Enter);
        const auto &title = CONJURE_REQUIRE_NOT_NULL(record().find("move_script_paths"));
        CHECK(record().text_of(title) == "Rename File");
        CHECK(says("The following scripts load old.png by its path:"));
        CHECK(says("Loader.cs   Lines 2, 3, 4, 5, 6, 7, and 8") == follows);
        CHECK(says("Change by Hand") == byHand);
        CHECK(says("Builder.cs   Line 2") == byHand);
        CHECK(button_text("confirm") == (follows ? "Rename and Update Paths" : "Rename Anyway"));
        CHECK(button_text("alternative") == (follows ? "Rename Anyway" : ""));
        CHECK(button_text("cancel") == "Cancel");
        CHECK(ImGui::GetCurrentContext()->NavId == CONJURE_REQUIRE_NOT_NULL(record().find("confirm")).id);
        CHECK(std::filesystem::exists(assets / "old.png"));
        const bool moved = answer != "escape";
        const bool updated = follows && answer == "enter";
        if (answer == "anyway") {
            const auto key = follows ? "alternative" : "confirm";
            ImGui::ActivateItemByID(CONJURE_REQUIRE_NOT_NULL(record().find(key)).id);
            frames(scope, panel, editor, 5);
        } else {
            press(moved ? ImGuiKey_Enter : ImGuiKey_Escape);
        }
        CHECK(record().find("move_script_paths") == nullptr);
        const auto stays = [&](bool renamed, bool changed) {
            CHECK(std::filesystem::exists(assets / "old.png") == !renamed);
            CHECK(std::filesystem::exists(assets / "new.png") == renamed);
            if (follows) {
                const std::string expected = script_with(changed ? "new.png" : "old.png");
                CHECK(editor_test::read_text_file(assets / "Loader.cs") == expected);
            }
            if (byHand) {
                CHECK(editor_test::read_text_file(assets / "Builder.cs") == built);
            }
        };
        stays(moved, updated);
        if (moved) {
            (void) editor.ok("history.undo");
            stays(false, false);
        }
    }

    TEST_CASE("asset_browser_panel - moving what a script loads by its path asks first, and can update the path") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("scene.save");
        const auto assets = editor.project_directory() / "assets";
        for (const std::string_view name : {"one.png", "two.png", "art/inner.png"}) {
            (void) editor_test::write_tiny_png(assets / name);
            (void) editor.ok("asset.import", core::json::object({{"source", name}}));
        }
        const auto script_with = [](std::string_view folder, usize moved) {
            std::string text = "class Loader { void Load() {\n";
            usize line = 2;
            for (const std::string_view name : {"one.png", "two.png", "art/inner.png"}) {
                const bool follows = (moved & (usize{1} << line++)) != 0;
                text += std::format("AssetRef<Texture>.Find(\"{}{}\");\n", follows ? folder : "", name);
            }
            return text + "} }\n";
        };
        // The lines of the script whose files move, as bits.
        usize lines = 0;
        std::vector<std::string_view> picked = {};
        std::string_view asks = {};
        std::string_view says_what = {};
        std::string_view where = {};
        SUBCASE("a file") {
            lines = 1 << 2;
            picked = {"one.png"};
            asks = "Move File";
            says_what = "The following scripts load one.png by its path:";
            where = "Loader.cs   Line 2";
        }
        SUBCASE("two files") {
            lines = (1 << 2) | (1 << 3);
            picked = {"one.png", "two.png"};
            asks = "Move Files";
            says_what = "The following scripts use the old paths:";
            where = "Loader.cs   Lines 2 and 3";
        }
        SUBCASE("a folder") {
            lines = 1 << 4;
            picked = {"art"};
            asks = "Move Folder";
            says_what = "The following scripts load art by its path:";
            where = "Loader.cs   Line 4";
        }
        std::ofstream(assets / "Loader.cs", std::ios::binary) << script_with("", 0);
        (void) editor.ok("asset.import", core::json::object({{"source", "Loader.cs"}}));
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        frames(scope, panel, editor, 3);
        auto &io = ImGui::GetIO();
        const auto control = io.ConfigMacOSXBehaviors ? ImGuiMod_Super : ImGuiMod_Ctrl;
        for (usize index = 0; index < picked.size(); ++index) {
            io.AddKeyEvent(control, index != 0);
            click(editor, panel, scope, row_of(editor, panel, scope, picked[index]));
        }
        io.AddKeyEvent(control, true);
        move_key(editor, panel, scope, ImGuiKey_X);
        io.AddKeyEvent(control, false);
        frames(scope, panel, editor, 2);
        open_folder(editor, panel, scope, "scenes");
        io.AddKeyEvent(control, true);
        move_key(editor, panel, scope, ImGuiKey_V);
        io.AddKeyEvent(control, false);
        frames(scope, panel, editor, 8);

        CHECK(asked() == asks);
        CHECK(says(says_what));
        CHECK(says(where));
        CHECK(button_text("confirm") == "Move and Update Paths");
        CHECK(button_text("alternative") == "Move Anyway");
        CHECK(button_text("cancel") == "Cancel");
        CHECK(std::filesystem::exists(assets / picked.front()));
        ImGui::ActivateItemByID(CONJURE_REQUIRE_NOT_NULL(record().find("confirm")).id);
        frames(scope, panel, editor, 5);
        CHECK(asked().empty());
        for (const std::string_view name : picked) {
            CHECK_FALSE(std::filesystem::exists(assets / name));
            CHECK(std::filesystem::exists(assets / "scenes" / name));
        }
        CHECK(editor_test::read_text_file(assets / "Loader.cs") == script_with("scenes/", lines));
    }

    TEST_CASE("regression - #424 a script dropped alone is imported, and Undo takes it away") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("scene.save");
        const testing::temp_directory outside("drop");
        const std::filesystem::path script = outside.write_file("Slime.cs", "class Slime {}\n");
        const std::filesystem::path assets = editor.project_directory() / "assets";
        asset_browser_panel panel = {};
        const testing::log_capture logs;
        const usize steps = editor.context().undo().size();
        const std::array<std::string, 1> drop = {dropped_path(script)};
        panel.import_files(editor.context(), drop);
        finish_import(editor, panel);
        CHECK(logs.count(core::log_level::WARN) == 0);
        CHECK(editor_test::read_text_file(assets / "Slime.cs") == "class Slime {}\n");
        const core::json::document info = editor.ok("asset.info", core::json::object({{"asset", "Slime.cs"}}));
        CHECK(info.root()["status"].as_string() == "OK");
        CHECK(info.root()["importer"].as_string() == "conjure.scripting.script_source_importer");
        CHECK(editor.context().undo().size() == steps + 1);
        (void) editor.ok("history.undo");
        CHECK_FALSE(std::filesystem::exists(assets / "Slime.cs"));
    }

    TEST_CASE("asset_browser_panel - a script is listed as a Script, and a deleted one comes back with Undo") {
        editor_test::headless_editor editor = {};
        const std::filesystem::path script = editor.project_directory() / "assets" / "scripts" / "Slime.cs";
        const std::string source = "class Slime {}\r\n// \xC3\xA9";
        REQUIRE(write_bytes(script, std::vector<std::byte>(
          reinterpret_cast<const std::byte *>(source.data()),
          reinterpret_cast<const std::byte *>(source.data() + source.size())
        )));
        (void) editor.ok("asset.import", core::json::object({{"source", "scripts/Slime.cs"}}));
        const std::string uuid = uuid_of(editor, "scripts/Slime.cs");
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        frames(scope, panel, editor, 2);
        open_folder(editor, panel, scope, "scripts");
        REQUIRE(panel.rows_drawn() == 1);
        const std::string row(record().text_of(items_of(kit::widget_kind::TABLE_ROW)[0]));
        CAPTURE(row);
        CHECK(row.starts_with("Slime.cs"));
        CHECK(row.find("Script") != std::string::npos);
        CHECK(row.find("Script source") == std::string::npos);
        CHECK(row.ends_with("OK"));

        (void) editor.ok("asset.delete", core::json::object({{"asset", uuid}}));
        CHECK_FALSE(std::filesystem::exists(script));
        (void) editor.ok("history.undo");
        CHECK(editor_test::read_text_file(script) == source);
        CHECK(uuid_of(editor, "scripts/Slime.cs") == uuid);
    }

    TEST_CASE("regression - #424 a script renamed outside the editor leaves no row of the file that is gone") {
        // The .meta stays behind when another program renames a file, and its record with it. The scripts that compile
        // are the files that are there, so a row for one that is not would name a script the game has not got.
        editor_test::headless_editor editor = {};
        const std::filesystem::path assets = editor.project_directory() / "assets";
        REQUIRE(write_bytes(assets / "scripts" / "Slime.cs", std::vector<std::byte>(3, std::byte{'/'})));
        (void) editor_test::write_tiny_png(assets / "pictures" / "kept.png");
        for (const std::string_view name : {"scripts/Slime.cs", "pictures/kept.png"}) {
            (void) editor.ok("asset.import", core::json::object({{"source", name}}));
        }
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        frames(scope, panel, editor, 2);
        open_folder(editor, panel, scope, "scripts");
        REQUIRE(listed_row("Slime.cs").has_value());
        std::error_code error = {};
        std::filesystem::rename(assets / "scripts" / "Slime.cs", assets / "scripts" / "Ooze.cs", error);
        REQUIRE_FALSE(error);
        REQUIRE(std::filesystem::remove(assets / "pictures" / "kept.png", error));
        assets::asset_database *database = editor.context().asset_database();
        REQUIRE(database != nullptr);
        CONJURE_REQUIRE_OK(database->scan());
        frames(scope, panel, editor, 2);
        CHECK(panel.rows_drawn() == 1);
        CHECK(listed_row("Ooze.cs").has_value());
        CHECK_FALSE(listed_row("Slime.cs").has_value());
        // Any other asset whose file is gone keeps its row: what refers to it is found by it.
        open_folder(editor, panel, scope, "pictures");
        CHECK(listed_row("kept.png").has_value());
    }

    TEST_CASE("asset_browser_panel - a script made with New script has a script's tile at once") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("scene.save");
        editor.context().user_settings().assetsView = assets_view::TILES;
        (void) editor.ok("script.create", core::json::object({{"name", "Mover"}}));
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        scope.set_mouse(math::vec2(1200.0f, 700.0f), false);
        frames(scope, panel, editor, 2);
        open_folder(editor, panel, scope, "scripts");
        const std::optional<kit::rect> tile = tile_of("Mover");
        REQUIRE(tile.has_value());
        CHECK(vertices_of(kit::colour_token::BAND_SCRIPT, *tile) > 0);
        CHECK(vertices_of(kit::colour_token::WARNING, *tile) == 0);
        const core::json::document info = editor.ok("asset.info", core::json::object({{"asset", "scripts/Mover.cs"}}));
        CHECK(info.root()["status"].as_string() == "OK");
        CHECK(info.root()["type"].as_string() == "conjure.scripting.script_source");
    }

    TEST_CASE("asset_browser_panel - #422 a script opens by double click, Enter and its menu in List and Tiles") {
        editor_test::headless_editor editor = {};
        constexpr std::string_view SCRIPT = "assets://enemies/Slime.cs";
        (void) editor.ok("script.write", editor_test::script_write_args(SCRIPT, "class Slime {}"));
        // Resolving a caption or a class instead of the selected asset path would open the wrong file or neither.
        (void) editor.ok("script.write", editor_test::script_write_args("Slime.cs", "class Slime {}"));
        const std::filesystem::path expected = editor.project_directory() / "assets" / "enemies" / "Slime.cs";
        std::vector<bool> shown = {};
        editor.context().set_file_opener([&](const std::filesystem::path &file, bool showInFolder) {
            CHECK(std::filesystem::equivalent(file, expected));
            shown.push_back(showInFolder);
            return core::result<void>::success();
        });
        bool search = false;
        SUBCASE("row in the open folder") {}
        SUBCASE("tile in the open folder") {
            editor.context().user_settings().assetsView = assets_view::TILES;
        }
        SUBCASE("row found by search") {
            search = true;
        }
        SUBCASE("tile found by search") {
            editor.context().user_settings().assetsView = assets_view::TILES;
            search = true;
        }
        const usize steps = editor.context().undo().size();
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        frames(scope, panel, editor, 2);
        if (search) {
            type_filter(editor, panel, scope, "slime");
        } else {
            open_folder(editor, panel, scope, "enemies");
        }
        math::vec2 point = {};
        if (editor.context().user_settings().assetsView == assets_view::TILES) {
            const auto tile = tile_of(search ? "Slime enemies" : "Slime");
            REQUIRE(tile.has_value());
            point = tile->centre();
        } else {
            const auto row = listed_row(search ? "enemies/Slime.cs" : "Slime.cs");
            REQUIRE(row.has_value());
            point = row_point(*row);
        }
        click_at(editor, panel, scope, point);
        CHECK(panel.selected_path() == SCRIPT);
        CHECK(shown.empty());
        double_click_at(editor, panel, scope, point);
        CHECK(shown == std::vector<bool>{false});
        ImGui::GetIO().AddKeyEvent(ImGuiKey_Enter, true);
        draw_frame(scope, panel, editor);
        ImGui::GetIO().AddKeyEvent(ImGuiKey_Enter, false);
        frames(scope, panel, editor, 2);
        CHECK(shown == std::vector<bool>{false, false});

        for (const std::string_view key : {"open_script", "show_in_folder"}) {
            right_click_at(editor, panel, scope, point);
            CHECK(menu_labels() == std::vector<std::string>{
              "Properties", "Rename F2", "Cut Ctrl+X", "Duplicate Ctrl+D", "Open script", "Reimport",
              REVEAL_LABEL, "Copy Path", "Copy Relative Path", "Copy UUID", "Delete Del",
            });
            const auto items = items_of(kit::widget_kind::MENU_ITEM);
            REQUIRE(items.size() == 11);
            CHECK(has_flag(items[3].state, kit::item_state_flags::DISABLED));
            const auto separators = items_of(kit::widget_kind::SEPARATOR);
            CHECK(std::any_of(separators.begin(), separators.end(), [&](const kit::record_item &item) {
                return item.bounds.centre().y > items[5].bounds.max.y &&
                  item.bounds.centre().y < items[6].bounds.min.y;
            }));
            ImGui::ActivateItemByID(CONJURE_REQUIRE_NOT_NULL(record().find(key)).id);
            frames(scope, panel, editor, 2);
        }
        CHECK(shown == std::vector<bool>{false, false, false, true});
        CHECK(panel.selected_path() == SCRIPT);
        CHECK_FALSE(panel.take_open_scene_request().has_value());
        CHECK(editor.context().undo().size() == steps);
    }

    TEST_CASE("asset_browser_panel - #422 a script refusal reaches the Console once, scenes and prefabs still open") {
        editor_test::headless_editor editor = {};
        make_prefab(editor);
        (void) editor.ok("script.create", core::json::object({{"name", "Mover"}}));
        usize attempts = 0;
        editor.context().set_file_opener([&attempts](const std::filesystem::path &, bool) -> core::result<void> {
            ++attempts;
            return core::make_error(core::error_code::IO_FAILURE, "The system refused.");
        });
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        frames(scope, panel, editor, 2);
        const testing::log_capture logs;
        const usize steps = editor.context().undo().size();
        double_click(editor, panel, scope, row_of(editor, panel, scope, "scripts/Mover.cs"));
        CHECK(attempts == 1);
        CHECK(logs.contains(core::log_level::WARN, "ui: script.open failed: The system refused."));
        CHECK(logs.count(core::log_level::WARN) == 1);
        CHECK_FALSE(panel.take_open_scene_request().has_value());
        CHECK(editor.context().undo().size() == steps);

        double_click(editor, panel, scope, row_of(editor, panel, scope, TEST_SCENE));
        CHECK(panel.take_open_scene_request() == std::optional<std::string>(std::string(TEST_SCENE)));
        double_click(editor, panel, scope, row_of(editor, panel, scope, "prefabs/cell.prefab.json"));
        REQUIRE(editor.context().viewed_prefab() != nullptr);
        CHECK(editor.context().undo().size() == steps);
        editor.context().leave_prefab();
        const usize cell = row_of(editor, panel, scope, "prefabs/cell.prefab.json");
        click_asset_menu(editor, panel, scope, cell, asset_browser_panel::INSTANTIATE_ITEM);
        CHECK(editor.context().undo().size() == steps + 1);
        CHECK(attempts == 1);

        // A changed importer takes effect before a new cook replaces the old type. The .cs ending stays.
        auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        const auto id = database.find_by_path("assets://scripts/Mover.cs");
        REQUIRE(id.has_value());
        CONJURE_REQUIRE_OK(database.set_importer(*id, conjure::ui::UI_DOCUMENT_IMPORTER_ID));
        frames(scope, panel, editor, 2);
        const usize row = row_of(editor, panel, scope, "scripts/Mover.cs");
        double_click(editor, panel, scope, row);
        right_click(editor, panel, scope, row);
        CHECK(menu_labels() == std::vector<std::string>{
          "Properties", "Rename F2", "Cut Ctrl+X", "Duplicate Ctrl+D", "Reimport",
          REVEAL_LABEL, "Copy Path", "Copy Relative Path", "Copy UUID", "Delete Del",
        });
        CHECK(attempts == 1);
    }

    TEST_CASE("asset_browser_panel - Undo of New script leaves neither a tile nor an asset, and Redo returns the one") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("scene.save");
        editor.context().user_settings().assetsView = assets_view::TILES;
        (void) editor.ok("script.create", core::json::object({{"name", "Keeper"}}));
        (void) editor.ok("script.create", core::json::object({{"name", "Mover"}}));
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        scope.set_mouse(math::vec2(1200.0f, 700.0f), false);
        frames(scope, panel, editor, 2);
        open_folder(editor, panel, scope, "scripts");
        REQUIRE(tile_of("Mover").has_value());
        assets::asset_database *database = editor.context().asset_database();
        REQUIRE(database != nullptr);
        const std::optional<assets::asset_id> id = database->find_by_path("assets://scripts/Mover.cs");
        REQUIRE(id.has_value());

        (void) editor.ok("history.undo");
        frames(scope, panel, editor, 2);
        CHECK(tile_of("Keeper").has_value());
        CHECK_FALSE(tile_of("Mover").has_value());
        // No record is left that would still say what the file was.
        CHECK_FALSE(database->find(*id).has_value());
        CHECK_FALSE(database->find_by_path("assets://scripts/Mover.cs").has_value());

        (void) editor.ok("history.redo");
        frames(scope, panel, editor, 2);
        const std::optional<kit::rect> back = tile_of("Mover");
        REQUIRE(back.has_value());
        CHECK(vertices_of(kit::colour_token::BAND_SCRIPT, *back) > 0);
        CHECK(database->find_by_path("assets://scripts/Mover.cs") == id);
    }
#endif

    TEST_CASE("asset_browser_panel - several loose files dropped together behave like a folder, one step for all") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("scene.save");
        const testing::temp_directory outside("drop");
        const std::filesystem::path png = editor_test::write_tiny_png(outside.path() / "loose.png");
        const std::filesystem::path text = outside.write_file("loose.txt", "kept");
        const std::filesystem::path assets = editor.project_directory() / "assets";
        asset_browser_panel panel = {};
        const usize steps = editor.context().undo().size();
        const std::array<std::string, 2> drop = {dropped_path(png), dropped_path(text)};
        panel.import_files(editor.context(), drop);
        REQUIRE(panel.importing());
        finish_import(editor, panel);
        CHECK(std::filesystem::is_regular_file(assets / "loose.png"));
        CHECK(std::filesystem::is_regular_file(assets / "loose.txt"));
        REQUIRE(editor.context().undo().size() == steps + 1);
        CHECK(editor.context().undo().entries().back()->label == "Import 2 files");
        (void) editor.ok("history.undo");
        CHECK_FALSE(std::filesystem::exists(assets / "loose.png"));
        CHECK_FALSE(std::filesystem::exists(assets / "loose.txt"));
    }

    TEST_CASE("asset_browser_panel - a drop of more than 10,000 files has no Import, only a sentence and Close") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("scene.save");
        const testing::temp_directory outside("drop");
        const std::filesystem::path huge = outside.path() / "Huge";
        std::filesystem::create_directories(huge);
        for (usize index = 0; index <= asset_browser_panel::IMPORT_COUNT_CAP; ++index) {
            std::ofstream(huge / std::format("f{:05}.txt", index), std::ios::binary) << 'x';
        }
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        frames(scope, panel, editor, 2);
        const std::array<std::string, 1> drop = {dropped_path(huge)};
        panel.import_files(editor.context(), drop);
        REQUIRE(panel.has_pending_import());
        frames(scope, panel, editor, 2);
        CHECK(asked() == "Import Files");
        CHECK(editor_test::title_sign(asset_browser_panel::IMPORT_DIALOG_KEY) == kit::colour_token::ERR);
        CHECK(label_holds("This drop holds more than 10,000 files or folders. Drop smaller folders, a few at a time."));
        CHECK_FALSE(label_holds("One undo removes"));
        CHECK(record().find("confirm") == nullptr);
        const kit::record_item *close = record().find("cancel");
        REQUIRE(close != nullptr);
        CHECK(record().text_of(*close) == "Close");
        ImGui::ActivateItemByID(close->id);
        frames(scope, panel, editor, 3);
        editor.pump(2);
        CHECK_FALSE(panel.has_pending_import());
        CHECK_FALSE(panel.importing());
        CHECK_FALSE(std::filesystem::exists(editor.project_directory() / "assets" / "Huge"));
    }

    TEST_CASE("asset_browser_panel - a folder in place says that it stays where it is, and imports quietly") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("scene.save");
        const std::filesystem::path assets = editor.project_directory() / "assets";
        constexpr usize FILES = asset_browser_panel::IMPORT_QUESTION_THRESHOLD + 1;
        std::filesystem::create_directories(assets / "Here");
        for (usize index = 0; index < FILES; ++index) {
            std::ofstream(assets / "Here" / std::format("note{:03}.txt", index), std::ios::binary) << 'x';
        }
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        const testing::log_capture logs;
        frames(scope, panel, editor, 2);
        const usize steps = editor.context().undo().size();
        const std::array<std::string, 1> drop = {dropped_path(assets / "Here")};
        for (int round = 0; round < 2; ++round) {
            // The second round: each file's record already names no importer, so it is skipped quietly.
            CAPTURE(round);
            panel.import_files(editor.context(), drop);
            REQUIRE(panel.has_pending_import());
            frames(scope, panel, editor, 2);
            const auto &title = CONJURE_REQUIRE_NOT_NULL(record().find(asset_browser_panel::IMPORT_DIALOG_KEY));
            CHECK(record().text_of(title) == "Import Files");
            const std::string size = core::str::format_short_bytes(FILES);
            CHECK(says(std::format("The following files ({}) will be imported where they are:", size)));
            CHECK_FALSE(label_holds("copied"));
            const kit::record_item *confirm = record().find("confirm");
            REQUIRE(confirm != nullptr);
            ImGui::ActivateItemByID(confirm->id);
            frames(scope, panel, editor, 2);
            finish_import(editor, panel);
            // In place: registered with no importer, nothing to undo, and no WARN for files no importer reads.
            const core::json::document note =
              editor.ok("asset.info", core::json::object({{"asset", "Here/note000.txt"}}));
            CHECK(note.root()["status"].as_string() == "NO_IMPORTER");
            CHECK(editor.context().undo().size() == steps);
            CHECK(logs.count(core::log_level::WARN) == 0);
        }
    }

    TEST_CASE("asset_browser_panel - dropping an imported folder again copies nothing, adds no step and asks nothing") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("scene.save");
        const testing::temp_directory outside("drop");
        write_text_files(outside, 4);
        asset_browser_panel panel = {};
        const std::array<std::string, 1> drop = {dropped_path(outside.path() / "first")};
        panel.import_files(editor.context(), drop);
        finish_import(editor, panel);
        const usize steps = editor.context().undo().size();
        const testing::log_capture logs;
        panel.import_files(editor.context(), drop);
        CHECK_FALSE(panel.has_pending_import());
        CHECK_FALSE(panel.importing());
        editor.pump(3);
        CHECK(editor.context().undo().size() == steps);
        CHECK(logs.contains(core::log_level::WARN, "already exist"));
    }

    TEST_CASE("regression - a large file dropped alone again copies nothing, adds no step and asks nothing") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("scene.save");
        const testing::temp_directory outside("drop");
        // Past IMPORT_QUESTION_BYTES, so a drop of it would ask; its name is already in the project's assets.
        const std::filesystem::path large = outside.write_file("large.bin", "x");
        std::filesystem::resize_file(large, asset_browser_panel::IMPORT_QUESTION_BYTES + 1);
        const std::filesystem::path assets = editor.project_directory() / "assets";
        (void) editor_test::write_tiny_png(assets / "large.bin");
        const usize steps = editor.context().undo().size();
        asset_browser_panel panel = {};
        const testing::log_capture logs;
        const std::array<std::string, 1> drop = {dropped_path(large)};
        panel.import_files(editor.context(), drop);
        // Left out by the planner as in a folder: no question offering an Import that would be refused.
        CHECK_FALSE(panel.has_pending_import());
        CHECK_FALSE(panel.importing());
        editor.pump(3);
        CHECK(editor.context().undo().size() == steps);
        CHECK(logs.contains(core::log_level::WARN, "'assets://large.bin' already exists"));
        CHECK(std::filesystem::file_size(assets / "large.bin") == editor_test::tiny_png_bytes().size());
    }

    TEST_CASE("asset_browser_panel - a dropped folder lands in a folder of another letter case as the disk spells it") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("scene.save");
        const std::filesystem::path assets = editor.project_directory() / "assets";
        (void) editor_test::write_tiny_png(assets / "sprites" / "old.png");
        (void) editor.ok("asset.import", core::json::object({{"source", "sprites/old.png"}}));
        const testing::temp_directory outside("drop");
        (void) editor_test::write_tiny_png(outside.path() / "Sprites" / "new.png");
        // On a disk that ignores letter case "Sprites" is the project's "sprites"; elsewhere it is a new folder.
        const bool folded = std::filesystem::exists(assets / "Sprites");
        const std::string expected = folded ? "assets://sprites/new.png" : "assets://Sprites/new.png";
        asset_browser_panel panel = {};
        const testing::log_capture logs;
        const std::array<std::string, 1> drop = {dropped_path(outside.path() / "Sprites")};
        panel.import_files(editor.context(), drop);
        finish_import(editor, panel);
        const core::json::document info = editor.ok("asset.info", core::json::object({{"asset", expected}}));
        CHECK(info.root()["path"].as_string() == expected);
        CHECK(logs.count(core::log_level::WARN) == 0);
        if (folded) {
            CHECK(editor.fail("asset.info", core::json::object({{"asset", "Sprites/new.png"}})) ==
                  protocol_error_code::ASSET_NOT_FOUND);
        }
    }

    TEST_CASE("asset_browser_panel - a subfolder past the path limit is read, and a link to a folder is left out") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("scene.save");
        const testing::temp_directory outside("drop");
        // Pack/<segments>/deep.txt: the source passes 260 characters (Windows' classic limit), its copy stays short.
        const std::string segment(60, 'l');
        std::string relative = "Pack";
        usize length = outside.path().string().size() + relative.size();
        while (length < testing::PAST_MAX_PATH) {
            relative += "/" + segment;
            length += segment.size() + 1;
        }
        REQUIRE(outside.write_text(relative + "/deep.txt", "deep").has_value());
        REQUIRE(outside.write_text("Pack/top.txt", "top").has_value());
        (void) editor_test::write_tiny_png(outside.path() / "Elsewhere" / "linked.png");
        const std::string linkFailure =
          testing::link_folder(outside.path() / "Elsewhere", outside.path() / "Pack" / "link");
        asset_browser_panel panel = {};
        const testing::log_capture logs;
        const std::array<std::string, 1> drop = {dropped_path(outside.path() / "Pack")};
        panel.import_files(editor.context(), drop);
        if (linkFailure.empty()) {
            // The link is left out, so the drop asks first and names it.
            REQUIRE(panel.has_pending_import());
            imgui_frame_scope scope{};
            editor_test::ui_kit uiKit;
            frames(scope, panel, editor, 2);
            ImGui::ActivateItemByID(CONJURE_REQUIRE_NOT_NULL(record().find("confirm")).id);
            frames(scope, panel, editor, 2);
        }
        finish_import(editor, panel);
        const std::string deep = "assets://" + relative + "/deep.txt";
        CHECK(editor.ok("asset.info", core::json::object({{"asset", deep}})).root()["path"].as_string() == deep);
        CHECK(editor.ok("asset.info", core::json::object({{"asset", "Pack/top.txt"}})).root()["path"].as_string() ==
              "assets://Pack/top.txt");
        if (linkFailure.empty()) {
            CHECK(logs.contains(core::log_level::WARN, "link"));
            CHECK_FALSE(std::filesystem::exists(editor.project_directory() / "assets" / "Pack" / "link"));
        } else {
            MESSAGE("no folder link on this system: " << linkFailure);
        }
    }

#if !CONJURE_PLATFORM_WINDOWS
    TEST_CASE("asset_browser_panel - a subfolder that cannot be read is left out and named, the rest imports") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("scene.save");
        const testing::temp_directory outside("drop");
        REQUIRE(outside.write_text("Pack/locked/secret.txt", "x").has_value());
        REQUIRE(outside.write_text("Pack/open.txt", "open").has_value());
        const std::filesystem::path locked = outside.path() / "Pack" / "locked";
        std::filesystem::permissions(locked, std::filesystem::perms::none);
        std::error_code probe = {};
        const std::filesystem::directory_iterator listing(locked, probe);
        if (!probe) {
            // Running as root: every folder can be read.
            std::filesystem::permissions(locked, std::filesystem::perms::owner_all);
            MESSAGE("the folder stays readable for this user: nothing to check");
            return;
        }
        asset_browser_panel panel = {};
        const testing::log_capture logs;
        const std::array<std::string, 1> drop = {dropped_path(outside.path() / "Pack")};
        panel.import_files(editor.context(), drop);
        bool named = false;
        if (panel.has_pending_import()) {
            // Something is left out, so the drop asks first and names it.
            imgui_frame_scope scope{};
            editor_test::ui_kit uiKit;
            frames(scope, panel, editor, 2);
            named = says("Will Not Be Imported") && says("locked   Can't be read");
            ImGui::ActivateItemByID(CONJURE_REQUIRE_NOT_NULL(record().find("confirm")).id);
            frames(scope, panel, editor, 2);
        }
        finish_import(editor, panel);
        std::filesystem::permissions(locked, std::filesystem::perms::owner_all);
        CHECK(named);
        CHECK(logs.contains(core::log_level::WARN, "cannot be read"));
        CHECK(std::filesystem::is_regular_file(editor.project_directory() / "assets" / "Pack" / "open.txt"));
        CHECK_FALSE(std::filesystem::exists(editor.project_directory() / "assets" / "Pack" / "locked"));
    }
#endif

    TEST_CASE("asset_browser_panel - a drop lands while the filter field is still being edited") {
        editor_test::headless_editor editor = {};
        (void) editor_test::write_tiny_png(editor.project_directory() / "assets" / "one.png");
        (void) editor.ok("asset.import", core::json::object({{"source", "one.png"}}));
        (void) editor.ok("scene.save");
        const testing::temp_directory outside("drop");
        const std::filesystem::path hero = editor_test::write_tiny_png(outside.path() / "hero.png");
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        scope.set_mouse(math::vec2(450.0f, 300.0f), false);
        frames(scope, panel, editor, 2);
        const kit::record_item *filter = record().find("##" + std::string(asset_browser_panel::FILTER_KEY));
        REQUIRE(filter != nullptr);
        const u32 filterId = filter->id;
        ImGui::ActivateItemByID(filterId);
        frames(scope, panel, editor, 2);
        ImGui::GetIO().AddInputCharactersUTF8("hero");
        frames(scope, panel, editor, 2);
        REQUIRE(ImGui::GetActiveID() == filterId);
        CHECK(panel.filter() == "hero");
        const std::array<std::string, 1> drop = {dropped_path(hero)};
        panel.offer_drop(drop);
        draw_frame(scope, panel, editor);
        CHECK(panel.withdraw_drop());
        CHECK(std::filesystem::is_regular_file(editor.project_directory() / "assets" / "hero.png"));
    }

    TEST_CASE("asset_browser_panel - a drop lands in the open folder, also while a filter is typed, and undo takes it "
      "back") {
        editor_test::headless_editor editor = {};
        const std::filesystem::path assets = editor.project_directory() / "assets";
        (void) editor_test::write_tiny_png(assets / "textures" / "cell.png");
        (void) editor.ok("asset.import", core::json::object({{"source", "textures/cell.png"}}));
        (void) editor.ok("scene.save");
        const testing::temp_directory outside("drop");
        const std::filesystem::path hero = editor_test::write_tiny_png(outside.path() / "hero.png");
        const std::filesystem::path other = editor_test::write_tiny_png(outside.path() / "other.png");
        (void) editor_test::write_tiny_png(outside.path() / "Sprites" / "slime.png");
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        frames(scope, panel, editor, 2);
        open_folder(editor, panel, scope, "textures");
        const usize steps = editor.context().undo().size();
        const auto drop_here = [&](std::span<const std::string> paths) {
            panel.offer_drop(paths);
            draw_frame(scope, panel, editor);
            REQUIRE(panel.withdraw_drop());
            finish_import(editor, panel);
            frames(scope, panel, editor, 2);
        };
        SUBCASE("one file") {
            // The pointer over another folder of the tree changes nothing.
            for (const kit::record_item &item : items_of(kit::widget_kind::TREE_ROW)) {
                if (record().text_of(item) == "scenes") {
                    scope.set_mouse(item.bounds.centre(), false);
                }
            }
            drop_here(std::array<std::string, 1>{dropped_path(hero)});
            CHECK(std::filesystem::is_regular_file(assets / "textures" / "hero.png"));
            CHECK_FALSE(std::filesystem::exists(assets / "hero.png"));
            CHECK(listed_row("hero.png").has_value());
            REQUIRE(editor.context().undo().size() == steps + 1);
            (void) editor.ok("history.undo");
            CHECK_FALSE(std::filesystem::exists(assets / "textures" / "hero.png"));
        }
        SUBCASE("one file, a filter typed that does not match it") {
            type_filter(editor, panel, scope, "cell");
            drop_here(std::array<std::string, 1>{dropped_path(hero)});
            CHECK(std::filesystem::is_regular_file(assets / "textures" / "hero.png"));
            CHECK_FALSE(std::filesystem::exists(assets / "hero.png"));
            CHECK(panel.filter() == "cell");
            REQUIRE(editor.context().undo().size() == steps + 1);
            (void) editor.ok("history.undo");
            CHECK_FALSE(std::filesystem::exists(assets / "textures" / "hero.png"));
        }
        SUBCASE("a folder and a file together") {
            drop_here(std::array<std::string, 2>{dropped_path(outside.path() / "Sprites"), dropped_path(other)});
            CHECK(std::filesystem::is_regular_file(assets / "textures" / "Sprites" / "slime.png"));
            CHECK(std::filesystem::is_regular_file(assets / "textures" / "other.png"));
            CHECK_FALSE(std::filesystem::exists(assets / "Sprites"));
            CHECK(listed_row("Sprites").has_value());
            REQUIRE(editor.context().undo().size() == steps + 1);
            (void) editor.ok("history.undo");
            CHECK_FALSE(std::filesystem::exists(assets / "textures" / "Sprites"));
            CHECK_FALSE(std::filesystem::exists(assets / "textures" / "other.png"));
            CHECK(std::filesystem::is_regular_file(assets / "textures" / "cell.png"));
        }
        SUBCASE("a folder already in the project's assets imports where it is") {
            (void) editor_test::write_tiny_png(assets / "Kept" / "kept.png");
            drop_here(std::array<std::string, 1>{dropped_path(assets / "Kept")});
            CHECK_FALSE(uuid_of(editor, "Kept/kept.png").empty());
            CHECK_FALSE(std::filesystem::exists(assets / "textures" / "Kept"));
        }
        SUBCASE("the open folder gone from the disk: the nearest one above it") {
            std::filesystem::remove_all(assets / "textures");
            drop_here(std::array<std::string, 1>{dropped_path(hero)});
            CHECK(std::filesystem::is_regular_file(assets / "hero.png"));
            CHECK_FALSE(std::filesystem::exists(assets / "textures"));
        }
    }

    TEST_CASE("asset_browser_panel - the import field puts a file from outside into the open folder") {
        editor_test::headless_editor editor = {};
        const std::filesystem::path assets = editor.project_directory() / "assets";
        (void) editor_test::write_tiny_png(assets / "textures" / "cell.png");
        (void) editor.ok("asset.import", core::json::object({{"source", "textures/cell.png"}}));
        (void) editor_test::write_tiny_png(assets / "here.png");
        const testing::temp_directory outside("import");
        const std::filesystem::path hero = editor_test::write_tiny_png(outside.path() / "hero.png");
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        frames(scope, panel, editor, 2);
        open_folder(editor, panel, scope, "textures");
        const auto import = [&](const std::string &path) {
            const kit::record_item *field = record().find("##" + std::string(asset_browser_panel::IMPORT_FIELD_KEY));
            REQUIRE(field != nullptr);
            ImGui::ActivateItemByID(field->id);
            frames(scope, panel, editor, 2);
            ImGui::GetIO().AddInputCharactersUTF8(path.c_str());
            frames(scope, panel, editor, 2);
            ImGui::ActivateItemByID(record().find(asset_browser_panel::IMPORT_KEY)->id);
            frames(scope, panel, editor, 2);
        };
        import(dropped_path(hero));
        CHECK(std::filesystem::is_regular_file(assets / "textures" / "hero.png"));
        CHECK_FALSE(std::filesystem::exists(assets / "hero.png"));
        // A file that is an asset's already, by either way of naming it, imports where it is.
        import("here.png");
        CHECK_FALSE(uuid_of(editor, "here.png").empty());
        CHECK_FALSE(std::filesystem::exists(assets / "textures" / "here.png"));
        import(dropped_path(assets / "here.png"));
        CHECK_FALSE(std::filesystem::exists(assets / "textures" / "here.png"));
        // A path as a file manager copies it, with quotes around it, and with a space pasted along.
        import("\"" + dropped_path(editor_test::write_tiny_png(outside.path() / "quoted.png")) + "\" ");
        CHECK(std::filesystem::is_regular_file(assets / "textures" / "quoted.png"));
    }

    TEST_CASE("asset_browser_panel - a drop with a row's context menu open is not taken") {
        editor_test::headless_editor editor = {};
        (void) editor_test::write_tiny_png(editor.project_directory() / "assets" / "one.png");
        (void) editor.ok("asset.import", core::json::object({{"source", "one.png"}}));
        (void) editor.ok("scene.save");
        const testing::temp_directory outside("drop");
        const std::filesystem::path hero = editor_test::write_tiny_png(outside.path() / "hero.png");
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        frames(scope, panel, editor, 2);
        right_click(editor, panel, scope, row_of(editor, panel, scope, "one.png"));
        REQUIRE_FALSE(menu_labels().empty());
        // The pointer over the panel, away from the menu.
        scope.set_mouse(math::vec2(800.0f, 450.0f), false);
        draw_frame(scope, panel, editor);
        REQUIRE_FALSE(menu_labels().empty());
        const std::array<std::string, 1> drop = {dropped_path(hero)};
        panel.offer_drop(drop);
        draw_frame(scope, panel, editor);
        CHECK_FALSE(panel.withdraw_drop());
        CHECK_FALSE(std::filesystem::exists(editor.project_directory() / "assets" / "hero.png"));
        // The offer lasted one draw: the menu closing later does not bring the drop back.
        frames(scope, panel, editor, 2);
        CHECK_FALSE(std::filesystem::exists(editor.project_directory() / "assets" / "hero.png"));
    }

    TEST_CASE("asset_browser_panel - a drop while another one is being imported is refused") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("scene.save");
        const testing::temp_directory outside("drop");
        write_text_files(outside, 4);
        asset_browser_panel panel = {};
        const std::array<std::string, 1> first = {dropped_path(outside.path() / "first")};
        const std::array<std::string, 1> second = {dropped_path(outside.path() / "second")};
        panel.import_files(editor.context(), first);
        REQUIRE(panel.importing());
        const testing::log_capture logs;
        panel.import_files(editor.context(), second);
        CHECK(logs.contains(core::log_level::WARN, "another drop is being imported"));
        finish_import(editor, panel);
        CHECK(std::filesystem::is_directory(editor.project_directory() / "assets" / "first"));
        CHECK_FALSE(std::filesystem::exists(editor.project_directory() / "assets" / "second"));
    }

    TEST_CASE("asset_browser_panel - List and Tiles open the source written by one Apply and leave Undo alone") {
        editor_test::headless_editor editor = {};
        auto &context = editor.context();
        const auto root = editor.create_entity("Cell");
        const auto part = editor.create_entity("Cap", root);
        const auto made = editor.ok("prefab.create", core::json::object({{"entity", root}, {"path", "prefabs/cell"}}));
        const auto path = editor.project_directory() / "assets/prefabs/cell.prefab.json";
        const auto original = editor_test::read_text_file(path);
        (void) editor.ok("entity.rename", core::json::object({{"entity", part}, {"name", "Cover"}}));
        (void) editor.ok("entity.rename", core::json::object({{"entity", root}, {"name", "Placed"}}));
        const auto list = editor.ok("prefab.changes", core::json::object({{"entity", root}}));
        const auto changes = list.root()["changes"];
        REQUIRE(changes.size() == 2);
        REQUIRE(changes[0]["copy"].as_string() == "Cover");
        const auto steps = context.undo().cursor();
        (void) editor.ok("prefab.apply", core::json::object({{"entity", root}, {"change", changes[0]["key"]}}));
        REQUIRE(context.undo().cursor() == steps + 1);
        SUBCASE("List") {
            context.user_settings().assetsView = assets_view::LIST;
        }
        SUBCASE("Tiles") {
            context.user_settings().assetsView = assets_view::TILES;
        }
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        frames(scope, panel, editor, 2);
        open_folder(editor, panel, scope, "prefabs");
        if (context.user_settings().assetsView == assets_view::TILES) {
            const auto tile = tile_of("cell");
            REQUIRE(tile.has_value());
            double_click_at(editor, panel, scope, tile->centre());
        } else {
            double_click(editor, panel, scope, row_of(editor, panel, scope, "cell.prefab.json"));
        }
        const auto &view = CONJURE_REQUIRE_NOT_NULL(context.viewed_prefab());
        CHECK(view.id.to_string() == made.root()["uuid"].as_string());
        CHECK(view.scene.name_of(view.root).view() == "Cell");
        const auto parts = view.scene.tree().children_of(view.root);
        REQUIRE(parts.size() == 1);
        CHECK(view.scene.name_of(parts.front()).view() == "Cover");
        CHECK_FALSE(view.dirty);
        context.leave_prefab();
        CHECK(context.viewed_prefab() == nullptr);
        CHECK(context.undo().cursor() == steps + 1);
        (void) editor.ok("history.undo");
        CHECK(editor_test::read_text_file(path) == original);
        const auto restored = editor.ok("prefab.changes", core::json::object({{"entity", root}}));
        CHECK(restored.root()["changes"].size() == 2);
    }

    TEST_CASE("asset_browser_panel - a click selects a row, a double click opens a scene or prefab") {
        editor_test::headless_editor editor = {};
        make_prefab(editor);
        (void) editor.ok("scene.save_as", core::json::object({{"path", "scenes/other"}}));
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        frames(scope, panel, editor, 2);
        click(editor, panel, scope, row_of(editor, panel, scope, "scenes/test.scene.json"));
        CHECK(panel.selected_path() == TEST_SCENE);
        CHECK(editor.context().scene_path() == "assets://scenes/other.scene.json");
        // The selected look: everything on the row in accentText.
        CHECK(items_of(kit::widget_kind::TABLE_ROW)[row_of(editor, panel, scope, "scenes/test.scene.json")].text ==
          kit::colour_token::ACCENT_TEXT);
        // A double click asks the workspace to open the scene (behind its unsaved-changes question): the panel sends
        // no scene.open itself.
        CHECK_FALSE(panel.take_open_scene_request().has_value());
        double_click(editor, panel, scope, row_of(editor, panel, scope, "scenes/test.scene.json"));
        CHECK(panel.take_open_scene_request() == std::optional<std::string>(std::string(TEST_SCENE)));
        CHECK_FALSE(panel.take_open_scene_request().has_value());
        CHECK(editor.context().scene_path() == "assets://scenes/other.scene.json");
        // Only the explicit Instantiate action adds a copy and an Undo step.
        const usize undoSteps = editor.context().undo().size();
        double_click(editor, panel, scope, row_of(editor, panel, scope, "prefabs/cell.prefab.json"));
        CHECK(panel.selected_path().ends_with("prefabs/cell.prefab.json"));
        REQUIRE(editor.context().viewed_prefab() != nullptr);
        CHECK(editor.context().undo().size() == undoSteps);
        editor.context().leave_prefab();
        const usize prefab = row_of(editor, panel, scope, "prefabs/cell.prefab.json");
        click_asset_menu(editor, panel, scope, prefab, asset_browser_panel::INSTANTIATE_ITEM);
        CHECK(editor.context().undo().size() == undoSteps + 1);
    }

#if defined(CONJURE_WITH_AUDIO) && CONJURE_WITH_AUDIO
    TEST_CASE("asset_browser_panel - sound selection follows once and activation or its menu opens Properties") {
        editor_test::headless_editor editor = {};
        (void) editor_test::write_silent_wav(editor.project_directory() / "assets" / "bell.wav", 0.1);
        (void) editor.ok("asset.import", core::json::object({{"source", "bell.wav"}}));
        const std::string uuid = uuid_of(editor, "bell.wav");
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        frames(scope, panel, editor, 2);
        const auto bell = [&] { return row_of(editor, panel, scope, "bell.wav"); };
        click(editor, panel, scope, bell());
        const auto follow = panel.take_properties_request();
        REQUIRE(follow.has_value());
        CHECK(follow->uuid == uuid);
        CHECK_FALSE(follow->open);
        CHECK_FALSE(panel.take_properties_request().has_value());
        double_click(editor, panel, scope, bell());
        const auto opened = panel.take_properties_request();
        REQUIRE(opened.has_value());
        CHECK(opened->open);
        CHECK(opened->uuid == uuid);
        CHECK(opened->sound);
        CHECK_FALSE(follow->sound);
        click_asset_menu(editor, panel, scope, bell(), asset_browser_panel::PROPERTIES_ITEM);
        const auto menu = panel.take_properties_request();
        REQUIRE(menu.has_value());
        CHECK(menu->open);
        CHECK(menu->uuid == uuid);
        CHECK_FALSE(menu->sound);
        const auto scenes = listed_row("scenes");
        REQUIRE(scenes.has_value());
        double_click(editor, panel, scope, *scenes);
        CHECK(panel.import_folder(editor.context()) == "scenes");
        CHECK_FALSE(panel.take_properties_request().has_value());
    }
#endif

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    TEST_CASE("asset_browser_panel - only activation opens the picture tab and Properties stays separate") {
        editor_test::headless_editor editor = {};
        (void) editor_test::write_tiny_png(editor.project_directory() / "assets" / "relay.png");
        (void) editor.ok("asset.import", core::json::object({{"source", "relay.png"}}));
        const auto uuid = uuid_of(editor, "relay.png");
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280, 800));
        editor_test::ui_kit uiKit;
        frames(scope, panel, editor, 2);
        const auto relay = [&] { return row_of(editor, panel, scope, "relay.png"); };
        double_click(editor, panel, scope, relay());
        const auto open = panel.take_properties_request();
        REQUIRE(open.has_value());
        CHECK(open->open);
        CHECK(open->picture);
        CHECK(open->uuid == uuid);
        click_asset_menu(editor, panel, scope, relay(), asset_browser_panel::PROPERTIES_ITEM);
        const auto menu = panel.take_properties_request();
        REQUIRE(menu.has_value());
        CHECK(menu->open);
        CHECK_FALSE(menu->picture);
        CHECK(menu->uuid == uuid);
    }
#endif

    TEST_CASE("asset_browser_panel - Enter on the row the keyboard is on asks to open its asset") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("scene.save");
        (void) editor.ok("scene.save_as", core::json::object({{"path", "scenes/other"}}));
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        frames(scope, panel, editor, 2);
        click(editor, panel, scope, row_of(editor, panel, scope, "scenes/test.scene.json"));
        REQUIRE(panel.selected_path() == TEST_SCENE);
        REQUIRE(editor.context().scene_path() == "assets://scenes/other.scene.json");
        ImGui::GetIO().AddKeyEvent(ImGuiKey_Enter, true);
        draw_frame(scope, panel, editor);
        ImGui::GetIO().AddKeyEvent(ImGuiKey_Enter, false);
        frames(scope, panel, editor, 2);
        CHECK(panel.take_open_scene_request() == std::optional<std::string>(std::string(TEST_SCENE)));
        CHECK(editor.context().scene_path() == "assets://scenes/other.scene.json");
    }

    TEST_CASE("asset_browser_panel - open_asset keeps dedicated actions and otherwise requests Properties") {
        editor_test::headless_editor editor = {};
        make_prefab(editor);
        const std::string prefab = uuid_of(editor, "prefabs/cell.prefab.json");
        asset_browser_panel panel = {};
        CHECK(panel.open_asset(editor.context(), TEST_SCENE, uuid_of(editor, TEST_SCENE)));
        CHECK(panel.take_open_scene_request() == std::optional<std::string>(std::string(TEST_SCENE)));
        const usize undoSteps = editor.context().undo().size();
        CHECK(panel.instantiate(editor.context(), prefab));
        CHECK(editor.context().undo().size() == undoSteps + 1);
        CHECK_FALSE(panel.take_properties_request().has_value());
        CHECK(panel.open_asset(editor.context(), "assets://prefabs/cell.prefab.json", prefab));
        REQUIRE(editor.context().viewed_prefab() != nullptr);
        CHECK_FALSE(panel.take_properties_request().has_value());
        editor.context().leave_prefab();
        CHECK(panel.open_asset(editor.context(), "assets://one.png", prefab));
        const auto request = panel.take_properties_request();
        REQUIRE(request.has_value());
        CHECK(request->open);
        CHECK(request->uuid == prefab);
        (void) editor.ok("scene.close", core::json::object({{"discard", true}}));
        const testing::log_capture logs;
        CHECK(panel.open_asset(editor.context(), "assets://prefabs/cell.prefab.json", prefab));
        REQUIRE(editor.context().viewed_prefab() != nullptr);
        CHECK_FALSE(panel.take_properties_request().has_value());
        CHECK_FALSE(editor.context().has_scene());
        editor.context().leave_prefab();
        CHECK(logs.count(core::log_level::WARN) == 0);
    }

    TEST_CASE("asset_browser_panel - a row's context menu reads in sentence case, its items each one command") {
        editor_test::headless_editor editor = {};
        make_prefab(editor);
        (void) editor.ok("scene.save_as", core::json::object({{"path", "scenes/other"}}));
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        capture_clipboard();
        editor_test::ui_kit uiKit;
        frames(scope, panel, editor, 2);

        // On a scene: Open scene, and the right click selected the row.
        right_click(editor, panel, scope, row_of(editor, panel, scope, "scenes/test.scene.json"));
        CHECK(panel.selected_path() == TEST_SCENE);
        CHECK(menu_labels() == std::vector<std::string>{
          "Properties", "Rename F2", "Cut Ctrl+X", "Duplicate Ctrl+D", "Reimport", "Open scene",
          REVEAL_LABEL, "Copy Path", "Copy Relative Path", "Copy UUID", "Delete Del",
        });
        // Delete is the error tone's: a destructive action.
        const kit::record_item *remove = record().find(asset_browser_panel::DELETE_ITEM);
        REQUIRE(remove != nullptr);
        CHECK(remove->text == kit::colour_token::ERR);
        ImGui::ActivateItemByID(record().find(asset_browser_panel::OPEN_SCENE_ITEM)->id);
        frames(scope, panel, editor, 2);
        CHECK(panel.take_open_scene_request() == std::optional<std::string>(std::string(TEST_SCENE)));
        CHECK(editor.context().scene_path() == "assets://scenes/other.scene.json");

        // On a prefab: Instantiate instead.
        right_click(editor, panel, scope, row_of(editor, panel, scope, "prefabs/cell.prefab.json"));
        CHECK(menu_labels() == std::vector<std::string>{
          "Properties", "Rename F2", "Cut Ctrl+X", "Duplicate Ctrl+D", "Reimport", "Instantiate",
          REVEAL_LABEL, "Copy Path", "Copy Relative Path", "Copy UUID", "Delete Del",
        });
        frames(scope, panel, editor, 1);

        // Escape closes the menu.
        ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        ImGui::GetIO().AddKeyEvent(ImGuiKey_Escape, true);
        draw_frame(scope, panel, editor);
        ImGui::GetIO().AddKeyEvent(ImGuiKey_Escape, false);
        frames(scope, panel, editor, 2);
        CHECK(menu_labels().empty());

        // Copy UUID puts the asset's uuid on the clipboard.
        const usize scene = row_of(editor, panel, scope, "scenes/test.scene.json");
        click_asset_menu(editor, panel, scope, scene, asset_browser_panel::COPY_UUID_ITEM);
        CHECK(std::string_view(ImGui::GetClipboardText()) == uuid_of(editor, TEST_SCENE));

        // Reimport, one asset.reimport (it logs no failure).
        const testing::log_capture logs;
        click_asset_menu(editor, panel, scope, scene, asset_browser_panel::REIMPORT_ITEM);
        CHECK(logs.count(core::log_level::WARN) == 0);
    }

    TEST_CASE("asset tiles - each file type has its icon and band, a caption leaves out the ending") {
        // Every look's icon is a built-in, and the types an editor lists have one of their own. A font's licence, which
        // only a .meta that names its importer reaches, is a file like any other.
        const std::span<const std::string_view> icons = kit::builtin_icon_names();
        for (const std::string_view type : {
               scene::SCENE_ASSET_TYPE_NAME, scene::PREFAB_ASSET_TYPE_NAME, std::string_view("conjure.renderer.model"),
               std::string_view("conjure.renderer.mesh"), std::string_view("conjure.renderer.texture"),
               std::string_view("conjure.renderer.material"), std::string_view("conjure.renderer.environment"),
               std::string_view("conjure.audio.clip"), std::string_view("conjure.text.font"),
               std::string_view("conjure.text.font_file"), conjure::ui::UI_DOCUMENT_TYPE_NAME,
               conjure::ui::UI_REGISTRY_TYPE_NAME, conjure::ui::UI_CONTRACTS_TYPE_NAME,
               std::string_view("conjure.scripting.script_source"), std::string_view("conjure.physics.collision_mesh"),
             }) {
            CAPTURE(type);
            const asset_tile_look look = look_of_asset(type);
            CHECK(look != asset_tile_look{});
            CHECK(std::find(icons.begin(), icons.end(), look.icon) != icons.end());
        }
        // Scanned and not imported yet, a record has its importer's id alone: the look is the type's already.
        CHECK(look_of_asset(scene::SCENE_IMPORTER_ID) == look_of_asset(scene::SCENE_ASSET_TYPE_NAME));
        CHECK(look_of_asset(scene::PREFAB_IMPORTER_ID) == look_of_asset(scene::PREFAB_ASSET_TYPE_NAME));
        CHECK(look_of_asset("conjure.renderer.gltf") == look_of_asset("conjure.renderer.model"));
        CHECK(look_of_asset("conjure.text.font_file_importer") == look_of_asset("conjure.text.font_file"));
        CHECK(look_of_asset(conjure::ui::UI_DOCUMENT_IMPORTER_ID) ==
          look_of_asset(conjure::ui::UI_DOCUMENT_TYPE_NAME));
        CHECK(look_of_asset(conjure::ui::UI_REGISTRY_IMPORTER_ID) ==
          look_of_asset(conjure::ui::UI_REGISTRY_TYPE_NAME));
        CHECK(look_of_asset(conjure::ui::UI_CONTRACTS_IMPORTER_ID) ==
          look_of_asset(conjure::ui::UI_CONTRACTS_TYPE_NAME));
        CHECK(look_of_asset("conjure.scripting.script_source_importer") ==
          look_of_asset("conjure.scripting.script_source"));
        CHECK(look_of_asset("conjure.scripting.script_source").icon == SCRIPT_TILE_ICON);
        CHECK(look_of_asset("conjure.scripting.script_source").band == kit::colour_token::BAND_SCRIPT);
        // The manifest beside the generated UI code belongs to the UI, whatever folder it lies in.
        CHECK(look_of_asset(conjure::ui::UI_CONTRACTS_TYPE_NAME).band == kit::colour_token::BAND_UI);
        CHECK(look_of_asset("game.quest") == asset_tile_look{});
        CHECK(look_of_asset("conjure.text.font_licence") == asset_tile_look{});
        CHECK(look_of_asset("") == asset_tile_look{});
        CHECK(std::find(icons.begin(), icons.end(), asset_tile_look{}.icon) != icons.end());
        CHECK(asset_tile_caption("title_scene.scene.json", "tile.texture") == "title_scene");
        CHECK(asset_tile_caption("levels/forest/camp.prefab.json", "tile.texture") == "camp");
        CHECK(asset_tile_caption("hud.ui.json", "tile.texture") == "hud");
        CHECK(asset_tile_caption("scripts/enemies/Slime.cs", SCRIPT_TILE_ICON) == "Slime");
        CHECK(asset_tile_caption("scripts/Generated/UI/ui.contracts.json", "tile.ui") == "ui");
        CHECK(asset_tile_caption("grass.png", "tile.texture") == "grass");
        CHECK(asset_tile_caption("notes.v2.txt", "tile.texture") == "notes.v2");
        CHECK(asset_tile_caption("LICENSE", "tile.texture") == "LICENSE");
        CHECK(asset_tile_caption(".gitkeep", "tile.texture") == ".gitkeep");
        CHECK(asset_tile_caption(".scene.json", "tile.texture") == ".scene");
        // The general file icon says no type, so the ending stays.
        CHECK(asset_tile_caption("docs/notes.txt", asset_tile_look{}.icon) == "notes.txt");
        CHECK(asset_tile_folder("textures/ui/cell.png") == "textures/ui");
        CHECK(asset_tile_folder("cell.png").empty());
    }

    TEST_CASE("asset_browser_panel - a streamed clip shows as music, another as a sound, and no .meta is written") {
        editor_test::headless_editor editor = {};
        const std::filesystem::path assets = editor.project_directory() / "assets";
        for (const std::string_view name : {"steps.wav", "theme.wav"}) {
            (void) editor_test::write_silent_wav(assets / name, 0.1);
        }
        (void) editor.ok("asset.import", core::json::object({{"source", "steps.wav"}}));
        const core::json::document streamed = core::json::object({{"storage", "streamed"}});
        (void) editor.ok("asset.import", core::json::object({{"source", "theme.wav"}, {"options", streamed}}));
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        const auto row = [](std::string_view name) {
            for (const kit::record_item &item : items_of(kit::widget_kind::TABLE_ROW)) {
                if (record().text_of(item).starts_with(name)) {
                    return std::string(record().text_of(item));
                }
            }
            return std::string();
        };
        // The kinds are read by a job.
        REQUIRE(editor_test::step_until([&] {
            draw_frame(scope, panel, editor);
        }, [&] {
            return row("theme.wav") == "theme.wav Music OK";
        }));
        CHECK(row("steps.wav") == "steps.wav Sound OK");
        for (const char *name : {"steps.wav", "theme.wav"}) {
            const core::json::document info = editor.ok("asset.info", core::json::object({{"asset", name}}));
            CHECK_FALSE(info.root()["settings"].contains("kind"));
        }
        // Stored in memory from now on, it is a sound again.
        const core::json::document inMemory = core::json::object({{"storage", "pcm"}});
        (void) editor.ok("asset.import", core::json::object({{"source", "theme.wav"}, {"options", inMemory}}));
        CHECK(editor_test::step_until([&] {
            draw_frame(scope, panel, editor);
        }, [&] {
            return row("theme.wav") == "theme.wav Sound OK";
        }));
    }

    TEST_CASE("asset_browser_panel - a clip whose cooked file cannot be read has no kind until it can") {
        editor_test::headless_editor editor = {};
        (void) editor_test::write_silent_wav(editor.project_directory() / "assets" / "theme.wav", 0.1);
        const core::json::document streamed = core::json::object({{"storage", "streamed"}});
        (void) editor.ok("asset.import", core::json::object({{"source", "theme.wav"}, {"options", streamed}}));
        assets::asset_database &database = *editor.context().asset_database();
        const std::optional<assets::asset_id> id = database.find_by_path("assets://theme.wav");
        REQUIRE(id.has_value());
        CONJURE_REQUIRE_OK(database.cache()->vfs().remove(database.cache()->blob_path(*id)));
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        const auto row = [] {
            for (const kit::record_item &item : items_of(kit::widget_kind::TABLE_ROW)) {
                if (record().text_of(item).starts_with("theme.wav")) {
                    return std::string(record().text_of(item));
                }
            }
            return std::string();
        };
        core::jobs::job_system *jobs = editor.context().engine_context().jobs;
        REQUIRE(jobs != nullptr);
        for (int frame = 0; frame < 5; ++frame) {
            draw_frame(scope, panel, editor);
            jobs->wait_idle();
        }
        CHECK(row() == "theme.wav Audio clip OK");
        // Imported again, the file is back with the hashes it had: only the second try can find it.
        (void) editor.ok("asset.reimport", core::json::object({{"asset", "theme.wav"}}));
        CHECK(editor_test::step_until([&] {
            draw_frame(scope, panel, editor);
        }, [&] {
            return row() == "theme.wav Music OK";
        }));
    }

    TEST_CASE("regression - #415 two records of one path are two rows, each selected and deleted alone") {
        editor_test::headless_editor editor = {};
        const std::filesystem::path file = editor.project_directory() / "assets" / "twice.png";
        const std::filesystem::path meta = assets::meta_path_of(file.generic_string());
        (void) editor_test::write_tiny_png(file);
        (void) editor.ok("asset.import", core::json::object({{"source", "twice.png"}}));
        assets::asset_database &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        const std::string first = uuid_of(editor, "twice.png");
        std::error_code error = {};
        REQUIRE(std::filesystem::remove(meta, error));
        CONJURE_REQUIRE_OK(database.scan());
        const std::string second = uuid_of(editor, "twice.png");
        REQUIRE(second != first);
        const std::optional<assets::asset_id> lost = core::uuid::parse(first);
        REQUIRE(lost.has_value());
        REQUIRE(database.is_shadowed(*lost));

        assets_view view = assets_view::LIST;
        kit::widget_kind kind = kit::widget_kind::TABLE_ROW;
        std::string_view shown = "twice.png";
        SUBCASE("as a list") {}
        SUBCASE("as tiles") {
            view = assets_view::TILES;
            kind = kit::widget_kind::GRID_TILE;
            shown = "twice";
        }
        editor.context().user_settings().assetsView = view;
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        const auto rows = [&] {
            std::vector<kit::record_item> found = {};
            for (const kit::record_item &item : items_of(kind)) {
                if (record().text_of(item).starts_with(shown)) {
                    found.push_back(item);
                }
            }
            return found;
        };
        const auto selected = [&] {
            // Selected, a row's text is accentText and a tile's fill accentSoft.
            const std::vector<kit::record_item> found = rows();
            return std::count_if(found.begin(), found.end(), [](const kit::record_item &item) {
                return item.text == kit::colour_token::ACCENT_TEXT || item.fill == kit::colour_token::ACCENT_SOFT;
            });
        };
        frames(scope, panel, editor, 3);
        // The file is there: it alone is listed, not the record it left behind.
        REQUIRE(rows().size() == 1);
        right_click_at(editor, panel, scope, rows()[0].bounds.centre());
        ImGui::ActivateItemByID(record().find(asset_browser_panel::COPY_UUID_ITEM)->id);
        frames(scope, panel, editor, 2);
        CHECK(std::string_view(ImGui::GetClipboardText()) == second);

        // Gone as well, both wait for their files, with one path.
        REQUIRE(std::filesystem::remove(file, error));
        REQUIRE(std::filesystem::remove(meta, error));
        CONJURE_REQUIRE_OK(database.scan());
        frames(scope, panel, editor, 3);
        REQUIRE(rows().size() == 2);
        CHECK(rows()[0].id != rows()[1].id);
        for (usize index = 0; index < 2; ++index) {
            CAPTURE(index);
            click_at(editor, panel, scope, rows()[index].bounds.centre());
            scope.set_mouse(math::vec2(1200.0f, 700.0f), false);
            frames(scope, panel, editor, 2);
            CHECK(selected() == 1);
            CHECK(panel.selected_path() == "assets://twice.png");
        }
        // Delete in one's menu takes that one off the list and leaves the other.
        right_click_at(editor, panel, scope, rows()[0].bounds.centre());
        ImGui::ActivateItemByID(record().find(asset_browser_panel::COPY_UUID_ITEM)->id);
        frames(scope, panel, editor, 2);
        const std::string copied = ImGui::GetClipboardText();
        CHECK((copied == first || copied == second));
        right_click_at(editor, panel, scope, rows()[0].bounds.centre());
        ImGui::ActivateItemByID(record().find(asset_browser_panel::DELETE_ITEM)->id);
        frames(scope, panel, editor, 3);
        CHECK(rows().size() == 1);
        CHECK_FALSE(database.contains(*core::uuid::parse(copied)));
        CHECK(database.contains(*core::uuid::parse(copied == first ? second : first)));
    }

    TEST_CASE("asset_browser_panel - a used file starts unresolved and its clear is undoable") {
        editor_test::headless_editor editor = {};
        const auto file = editor_test::write_tiny_png(editor.project_directory() / "assets/sky.png");
        const auto imported = editor.ok("asset.import", core::json::object({{"source", "sky.png"}}));
        const auto asset = imported.root()["uuid"].as_string();
        const auto sprite = editor.create_entity("Sprite");
        (void) editor.ok("component.add", core::json::object({
            {"entity", sprite}, {"type", "sprite"}, {"value", core::json::object({{"texture", asset}})}
        }));
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        frames(scope, panel, editor, 2);
        panel.request_delete(editor.context(), asset, "assets://sky.png");
        frames(scope, panel, editor, 3);
        const auto press = [&](std::string_view key) {
            ImGui::ActivateItemByID(CONJURE_REQUIRE_NOT_NULL(record().find(key)).id);
            frames(scope, panel, editor, 3);
        };
        CHECK(record().text_of(CONJURE_REQUIRE_NOT_NULL(record().find("resolution"))) == "Choose...");
        press("confirm");
        CHECK(std::filesystem::exists(file));
        press("resolution");
        CHECK(record().find("keep_file") == nullptr);
        CHECK(record().find("move_file") == nullptr);
        CHECK(record().find("replace_file") != nullptr);
        press("clear_file");
        press("confirm");
        CHECK_FALSE(std::filesystem::exists(file));
        const auto field = core::json::object({{"entity", sprite}, {"path", "sprite.texture"}});
        CHECK(editor.ok("component.get", field).root()["value"].is_null());
        (void) editor.ok("history.undo");
        CHECK(std::filesystem::exists(file));
        CHECK(editor.ok("component.get", field).root()["value"].as_string() == asset);
    }

    TEST_CASE("asset_browser_panel - a refused deletion of a used file keeps its question open") {
        editor_test::headless_editor editor = {};
        const auto file = editor_test::write_tiny_png(editor.project_directory() / "assets/sky.png");
        const auto imported = editor.ok("asset.import", core::json::object({{"source", "sky.png"}}));
        const auto asset = imported.root()["uuid"].as_string();
        const auto use = [&](std::string_view name) {
            const auto entity = editor.create_entity(name);
            (void) editor.ok("component.add", core::json::object({
              {"entity", entity}, {"type", "sprite"}, {"value", core::json::object({{"texture", asset}})}
            }));
            return entity;
        };
        const auto first = use("First");
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        frames(scope, panel, editor, 2);
        panel.request_delete(editor.context(), asset, "assets://sky.png");
        frames(scope, panel, editor, 3);
        const auto press = [&](std::string_view key) {
            ImGui::ActivateItemByID(CONJURE_REQUIRE_NOT_NULL(record().find(key)).id);
            frames(scope, panel, editor, 3);
        };
        press("resolution");
        press("clear_file");
        // A client uses the file once more, which the choice made knows nothing of.
        const auto second = use("Second");
        const auto steps = editor.context().undo().cursor();
        press("confirm");
        CHECK(std::filesystem::exists(file));
        CHECK(editor.context().undo().cursor() == steps);
        CHECK(record().find("resolution") != nullptr);
        CHECK(says("The files or references changed. Check again."));
        SUBCASE("Cancel leaves everything as it is") {
            press("cancel");
            CHECK(std::filesystem::exists(file));
        }
        SUBCASE("the choice still fits, and the next press deletes the file") {
            const auto texture_of = [&](const std::string &entity) {
                const auto field = core::json::object({{"entity", entity}, {"path", "sprite.texture"}});
                return std::string(editor.ok("component.get", field).root()["value"].as_string());
            };
            press("confirm");
            CHECK_FALSE(std::filesystem::exists(file));
            CHECK(editor.context().undo().cursor() == steps + 1);
            CHECK(texture_of(first).empty());
            CHECK(texture_of(second).empty());
            (void) editor.ok("history.undo");
            CHECK(std::filesystem::exists(file));
            CHECK(texture_of(first) == asset);
            CHECK(texture_of(second) == asset);
        }
        CHECK(record().find("resolution") == nullptr);
    }

    TEST_CASE("regression - a refused folder deletion asks again only about the file that something else uses since") {
        used_files test;
        const auto one = test.add_picture("box/one.png");
        const auto two = test.add_picture("box/two.png");
        (void) test.use(one);
        const auto entity = test.use(two);
        test.delete_folder("box");
        for (const usize row : {usize{0}, usize{1}}) {
            test.press("resolution", row);
            test.press("clear_file");
        }
        const auto chosen = test.choices();
        REQUIRE(chosen.size() == 2);
        // Clearing the second picture would change a file now that the question has not named.
        (void) test.add_material("wall.cmat", two);
        test.press("confirm");
        REQUIRE(test.choices().size() == 2);
        CHECK(test.choices()[0] == chosen[0]);
        CHECK(test.choices()[1] != chosen[1]);
        test.press("confirm");
        CHECK(std::filesystem::exists(test.root / "box/one.png"));
        CHECK(std::filesystem::exists(test.root / "box/two.png"));

        test.press("resolution", 1);
        test.press("clear_file");
        test.press("confirm");
        CHECK(test.choices().empty());
        CHECK_FALSE(std::filesystem::exists(test.root / "box"));
        CHECK(test.used_by(entity).empty());
        CHECK(editor_test::read_text_file(test.root / "wall.cmat").find(two) == std::string::npos);
        (void) test.editor.ok("history.undo");
        CHECK(std::filesystem::exists(test.root / "box/two.png"));
        CHECK(test.used_by(entity) == two);
        CHECK(editor_test::read_text_file(test.root / "wall.cmat").find(two) != std::string::npos);
    }

    TEST_CASE("regression - a refused folder deletion shows a file that came since and keeps the choices") {
        used_files test;
        const auto picture = test.add_picture("box/sky.png");
        (void) test.use(test.add_material("box/paint.cmat", picture));
        test.delete_folder("box");
        // The scene uses the material alone. Once that stays, the picture it uses itself needs a choice as well.
        test.press("resolution");
        test.press("keep_file");
        REQUIRE(test.choices().size() == 2);
        test.press("resolution", 1);
        test.press("clear_file");
        const auto chosen = test.choices();
        REQUIRE_FALSE(label_holds("late.txt"));
        editor_test::write_file_with_folders(test.root / "box/late.txt", "late");
        test.press("confirm");
        CHECK(std::filesystem::exists(test.root / "box/late.txt"));
        CHECK(label_holds("late.txt"));
        CHECK(test.choices() == chosen);

        test.press("confirm");
        CHECK(test.choices().empty());
        CHECK(std::filesystem::exists(test.root / "box/paint.cmat"));
        CHECK_FALSE(std::filesystem::exists(test.root / "box/sky.png"));
        CHECK_FALSE(std::filesystem::exists(test.root / "box/late.txt"));
    }

    TEST_CASE("regression - after a refused deletion the question deletes a file that nothing uses any more") {
        used_files test;
        const auto picture = test.add_picture("sky.png");
        const auto entity = test.use(picture);
        test.delete_file(picture, "assets://sky.png");
        test.press("resolution");
        test.press("clear_file");
        test.stop_using(entity);
        test.press("confirm");
        CHECK(std::filesystem::exists(test.root / "sky.png"));
        CHECK(test.choices().empty());
        test.press("confirm");
        CHECK_FALSE(std::filesystem::exists(test.root / "sky.png"));
        CHECK(record().find("confirm") == nullptr);
    }

    TEST_CASE("regression - the question about a missing file takes the same answer after a refusal") {
        used_files test;
        test.editor.context().user_settings().assetsView = assets_view::LIST;
        const auto gone = test.add_picture("gone.png");
        const auto grass = test.add_picture("grass.png");
        const auto first = test.use(gone);
        REQUIRE(std::filesystem::remove(test.root / "gone.png"));
        test.delete_file(gone, "assets://gone.png");
        REQUIRE(test.panel.has_pending_missing_delete());
        // Used once more since: the first answer was for something else, and is refused.
        const auto second = test.use(gone);
        SUBCASE("Replace") {
            const auto replace = [&] {
                test.press("alternative");
                const auto tiles = items_of(kit::widget_kind::GRID_TILE);
                REQUIRE(tiles.size() == 1);
                ImGui::ActivateItemByID(tiles.front().id);
                frames(test.scope, test.panel, test.editor, 3);
            };
            replace();
            REQUIRE(test.panel.has_pending_missing_delete());
            CHECK(test.used_by(first) == gone);
            replace();
            CHECK(test.used_by(first) == grass);
            CHECK(test.used_by(second) == grass);
        }
        SUBCASE("Remove References") {
            test.press("confirm");
            REQUIRE(test.panel.has_pending_missing_delete());
            CHECK(test.used_by(first) == gone);
            test.press("confirm");
            CHECK(test.used_by(first).empty());
            CHECK(test.used_by(second).empty());
        }
        SUBCASE("Remove References, and nothing uses the file any more") {
            test.stop_using(first);
            test.stop_using(second);
            test.press("confirm");
            REQUIRE(test.panel.has_pending_missing_delete());
            test.press("confirm");
        }
        CHECK_FALSE(test.panel.has_pending_missing_delete());
        CHECK(record().find("confirm") == nullptr);
        const auto id = core::uuid::parse(gone);
        REQUIRE(id.has_value());
        CHECK_FALSE(CONJURE_REQUIRE_NOT_NULL(test.editor.context().asset_database()).contains(*id));
    }

    TEST_CASE("asset_browser_panel - a skipped document shared by mixed and unchecked rows is explained once") {
        used_files test;
        const auto one = test.add_picture("box/one.png");
        const auto two = test.add_picture("box/two.png");
        (void) test.use(one);
        (void) test.add_material("paint.cmat", one);
        const auto broken = std::format(R"({{"textures":{{"normal":"{}","baseColour":"{}")", one, two);
        editor_test::write_file_with_folders(test.root / "paint.cmat", broken);
        test.delete_folder("box");

        usize used = 0;
        usize check = 0;
        usize problems = 0;
        for (const auto &label : items_of(kit::widget_kind::LABEL)) {
            const auto line = record().text_of(label);
            if (line.starts_with("Used by ")) {
                ++used;
                CHECK(line == "Used by test");
            }
            if (line.starts_with("Check ")) {
                ++check;
                CHECK(line == "Check paint.cmat");
            }
            if (line.find("Skipped 'assets://paint.cmat'") != std::string_view::npos) {
                ++problems;
            }
        }
        CHECK(used == 1);
        CHECK(check == 1);
        CHECK(problems == 1);
        CHECK(editor_test::read_text_file(test.root / "paint.cmat") == broken);
    }

    TEST_CASE("asset_browser_panel - a used folder too large to undo is left to the question about undo") {
        used_files test;
        const auto entity = test.use(test.add_picture("box/sky.png"));
        auto &context = test.editor.context();
        context.undo().set_size_limit(8);
        context.set_unrecorded_prompt_enabled(true);
        test.delete_folder("box");
        test.press("resolution");
        test.press("clear_file");
        test.press("confirm");
        // The same request waits there for its answer, so the deletion does not ask beside it.
        REQUIRE(context.unrecorded_prompt().has_value());
        CHECK(test.choices().empty());
        CHECK(record().find("confirm") == nullptr);
        CHECK(std::filesystem::exists(test.root / "box/sky.png"));
        const auto allowed = context.take_unrecorded_prompt();
        REQUIRE(allowed.has_value());
        const auto answer = context.dispatcher().dispatch(*allowed);
        REQUIRE(answer.has_value());
        CHECK(answer->ok);
        CHECK_FALSE(std::filesystem::exists(test.root / "box"));
        CHECK(test.used_by(entity).empty());
    }

    TEST_CASE("asset_browser_panel - no replacement is offered for a prefab that has instances") {
        constexpr std::string_view CELL = "assets://prefabs/cell.prefab.json";
        used_files test;
        make_prefab(test.editor);
        const auto prefab = uuid_of(test.editor, CELL);
        SUBCASE("whose file is there") {
            test.delete_file(prefab, CELL);
            test.press("resolution");
            CHECK(record().find("clear_file") != nullptr);
            CHECK(record().find("replace_file") == nullptr);
        }
        SUBCASE("whose file is gone") {
            REQUIRE(std::filesystem::remove(test.root / "prefabs/cell.prefab.json"));
            test.delete_file(prefab, CELL);
            REQUIRE(test.panel.has_pending_missing_delete());
            const auto &button = CONJURE_REQUIRE_NOT_NULL(record().find("confirm"));
            CHECK_FALSE(button.has(kit::item_state_flags::DISABLED));
            CHECK(record().find("alternative") == nullptr);
        }
    }

    TEST_CASE("asset_browser_panel - a choice in the reference table does not read the project again") {
        editor_test::headless_editor editor = {};
        const auto folder = editor.project_directory() / "assets/box";
        const auto add_file = [&](std::string_view name) {
            (void) editor_test::write_tiny_png(folder / name);
            return std::string(editor.ok("asset.import", core::json::object({
              {"source", std::format("box/{}", name)}
            })).root()["uuid"].as_string());
        };
        const auto use = [&](std::string_view asset) {
            (void) editor.ok("component.add", core::json::object({
              {"entity", editor.create_entity("Sprite")}, {"type", "sprite"},
              {"value", core::json::object({{"texture", asset}})}
            }));
        };
        const auto first = add_file("one.png");
        use(first);
        use(add_file("two.png"));
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        frames(scope, panel, editor, 3);
        const auto row = listed_row("box");
        REQUIRE(row.has_value());
        click_asset_menu(editor, panel, scope, *row, asset_browser_panel::DELETE_ITEM);
        frames(scope, panel, editor, 3);
        const auto choices = [] {
            std::vector<kit::record_item> found = {};
            for (const auto &item : record().items()) {
                if (record().key_of(item) == "resolution") {
                    found.push_back(item);
                }
            }
            return found;
        };
        const auto clear = [&](usize index) {
            REQUIRE(choices().size() == 2);
            ImGui::ActivateItemByID(choices()[index].id);
            frames(scope, panel, editor, 3);
            ImGui::ActivateItemByID(CONJURE_REQUIRE_NOT_NULL(record().find("clear_file")).id);
            frames(scope, panel, editor, 3);
            REQUIRE(choices().size() == 2);
            return std::string(record().text_of(choices()[index]));
        };
        const auto cleared = clear(0);
        CHECK(cleared != "Choose...");
        // A client uses a file once more. The next choice goes by what the first one read, and the deletion, which
        // reads the project again, is refused.
        use(first);
        CHECK(clear(1) == cleared);
        const auto steps = editor.context().undo().cursor();
        ImGui::ActivateItemByID(CONJURE_REQUIRE_NOT_NULL(record().find("confirm")).id);
        frames(scope, panel, editor, 3);
        CHECK(std::filesystem::exists(folder / "one.png"));
        CHECK(std::filesystem::exists(folder / "two.png"));
        CHECK(editor.context().undo().cursor() == steps);
        CHECK(choices().size() == 2);
    }

    TEST_CASE("asset_browser_panel - the files in a folder's question lead to their place") {
        editor_test::headless_editor editor = {};
        (void) editor_test::write_tiny_png(editor.project_directory() / "assets/box/sub/image.png");
        (void) editor.ok("asset.import", core::json::object({{"source", "box/sub/image.png"}}));
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        frames(scope, panel, editor, 3);
        const auto row = listed_row("box");
        REQUIRE(row.has_value());
        click_asset_menu(editor, panel, scope, *row, asset_browser_panel::DELETE_ITEM);
        frames(scope, panel, editor, 3);
        std::optional<kit::rect> file = {};
        for (const auto &item : record().items()) {
            if (record().key_of(item) == "text" && record().text_of(item) == "image.png") {
                file = item.bounds;
            }
        }
        REQUIRE(file.has_value());
        const math::vec2 at(file->min.x + 30.0f, file->centre().y);
        for (const bool down : {false, true, false}) {
            scope.set_mouse(at, down);
            draw_frame(scope, panel, editor);
        }
        CHECK(uiKit.kit().take_link() == "assets/box/sub/image.png");
    }

    TEST_CASE("asset_browser_panel - the project that uses a scene is Project Settings and not called missing") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("scene.save");
        (void) editor.ok("project.set_settings", core::json::object({
          {"settings", core::json::object({{"startup_scene", TEST_SCENE}})}
        }));
        (void) editor.ok("scene.close", core::json::object({{"discard", true}}));
        constexpr std::string_view USER = "Project Settings";
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        // Without a check every file counts as there, and nothing could be called missing.
        uiKit.kit().set_link_check([](std::string_view) { return false; });
        frames(scope, panel, editor, 3);
        const auto row = listed_row("scenes");
        REQUIRE(row.has_value());
        click_asset_menu(editor, panel, scope, *row, asset_browser_panel::DELETE_ITEM);
        frames(scope, panel, editor, 3);
        std::optional<math::vec2> at = {};
        for (const auto &item : record().items()) {
            const auto text = record().text_of(item);
            const auto place = text.find(USER);
            if (record().key_of(item) == "text" && place != std::string_view::npos) {
                const auto before = uiKit.kit().metrics().measure(kit::type_role::BODY, text.substr(0, place));
                at = math::vec2(item.bounds.min.x + before.x + 30.0f, item.bounds.centre().y);
            }
        }
        REQUIRE(at.has_value());
        scope.set_mouse(*at, false);
        frames(scope, panel, editor, 60);
        CHECK_FALSE(label_holds("Missing: "));
        // Its file is no name a person sees in the editor.
        CHECK_FALSE(label_holds(editor.context().project()->file_name()));
    }

    TEST_CASE("asset_browser_panel - keeping every used file leaves Delete disabled") {
        editor_test::headless_editor editor = {};
        const auto file = editor_test::write_tiny_png(editor.project_directory() / "assets/box/sky.png");
        const auto imported = editor.ok("asset.import", core::json::object({{"source", "box/sky.png"}}));
        (void) editor.ok("component.add", core::json::object({
            {"entity", editor.create_entity("Sky")}, {"type", "sprite"},
            {"value", core::json::object({{"texture", imported.root()["uuid"]}})}
        }));
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        frames(scope, panel, editor, 3);
        const auto row = listed_row("box");
        REQUIRE(row.has_value());
        click_asset_menu(editor, panel, scope, *row, asset_browser_panel::DELETE_ITEM);
        frames(scope, panel, editor, 3);
        const auto steps = editor.context().undo().cursor();
        for (const auto *button : {"resolution", "keep_file", "confirm"}) {
            ImGui::ActivateItemByID(CONJURE_REQUIRE_NOT_NULL(record().find(button)).id);
            frames(scope, panel, editor, 3);
        }
        CHECK(record().find("cancel") != nullptr);
        CHECK(std::filesystem::exists(file));
        CHECK(editor.context().undo().cursor() == steps);
    }

    TEST_CASE("asset_browser_panel - Delete and Del ask once for the whole folder in List, Tiles and the tree") {
        editor_test::headless_editor editor = {};
        const auto box = editor.project_directory() / "assets/box";
        const auto image = editor_test::write_tiny_png(box / "sub/image.png");
        REQUIRE(write_bytes(box / "plain", {}));
        REQUIRE(write_bytes(box / "sub/.hidden", {}));
        const auto imported = editor.ok("asset.import", core::json::object({{"source", "box/sub/image.png"}}));
        (void) editor.ok("scene.save");
        const auto sprite = core::json::object({{"texture", imported.root()["uuid"]}});
        const auto components = core::json::object({{"conjure.renderer.sprite", sprite}});
        (void) editor.ok("entity.create", core::json::object({{"name", "Sky"}, {"components", components}}));
        kit::widget_kind kind = kit::widget_kind::TABLE_ROW;
        bool menu = false;
        SUBCASE("list, Del") {}
        SUBCASE("list, menu") {
            menu = true;
        }
        SUBCASE("tiles, Del") {
            kind = kit::widget_kind::GRID_TILE;
        }
        SUBCASE("tiles, menu") {
            kind = kit::widget_kind::GRID_TILE;
            menu = true;
        }
        SUBCASE("tree, Del") {
            kind = kit::widget_kind::TREE_ROW;
        }
        SUBCASE("tree, menu") {
            kind = kit::widget_kind::TREE_ROW;
            menu = true;
        }
        if (kind == kit::widget_kind::GRID_TILE) {
            editor.context().user_settings().assetsView = assets_view::TILES;
        }
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        editor_test::ui_kit uiKit;
        frames(scope, panel, editor, 3);
        const auto steps = editor.context().undo().size();
        const auto items = items_of(kind);
        const auto row = std::find_if(items.begin(), items.end(), [](const kit::record_item &item) {
            return record().text_of(item).starts_with("box");
        });
        REQUIRE(row != items.end());
        const auto point = row->bounds.centre();
        if (menu) {
            right_click_at(editor, panel, scope, point);
            REQUIRE(menu_labels() == std::vector<std::string>{
              "Rename F2", "Cut Ctrl+X", "Duplicate Ctrl+D", REVEAL_LABEL,
              "Copy Path", "Copy Relative Path", "Copy UUID", "Delete Del",
            });
            ImGui::ActivateItemByID(CONJURE_REQUIRE_NOT_NULL(record().find(asset_browser_panel::DELETE_ITEM)).id);
        } else {
            click_at(editor, panel, scope, point);
            if (kind == kit::widget_kind::TREE_ROW) {
                CHECK(panel.import_folder(editor.context()) == "box");
            }
            ImGui::GetIO().AddKeyEvent(ImGuiKey_Delete, true);
            draw_frame(scope, panel, editor);
            ImGui::GetIO().AddKeyEvent(ImGuiKey_Delete, false);
        }
        frames(scope, panel, editor, 3);
        const auto &title = CONJURE_REQUIRE_NOT_NULL(record().find(asset_browser_panel::FOLDER_DIALOG_KEY));
        CHECK(record().text_of(title) == "Delete Folder");
        CHECK(says("The following file is still in use:"));
        CHECK(says("Used by test"));
        CHECK(says("All Files in the Folder"));
        for (const std::string_view name : {"plain", ".hidden", "image.png"}) {
            CAPTURE(name);
            CHECK(says(name));
        }
        CHECK(button_text("resolution") == "Choose...");
        CHECK(button_text("confirm") == "Delete");
        CHECK(CONJURE_REQUIRE_NOT_NULL(record().find("confirm")).has(kit::item_state_flags::DISABLED));
        ImGui::ActivateItemByID(CONJURE_REQUIRE_NOT_NULL(record().find("resolution")).id);
        frames(scope, panel, editor, 3);
        ImGui::ActivateItemByID(CONJURE_REQUIRE_NOT_NULL(record().find("clear_file")).id);
        frames(scope, panel, editor, 3);
        CHECK(button_text("resolution") == "None (Clear References)");
        CHECK(button_text("confirm") == "Delete 3 Files");
        CHECK(std::filesystem::exists(image));
        CHECK(editor.context().undo().size() == steps);
        ImGui::ActivateItemByID(CONJURE_REQUIRE_NOT_NULL(record().find("confirm")).id);
        frames(scope, panel, editor, 3);
        CHECK(record().find("confirm") == nullptr);
        CHECK_FALSE(std::filesystem::exists(box));
        CHECK(panel.import_folder(editor.context()).empty());
        CHECK(panel.selected_path().empty());
        CHECK_FALSE(listed_row("box").has_value());
        CHECK(editor.context().undo().size() == steps + 1);
        (void) editor.ok("history.undo");
        CHECK(std::filesystem::exists(box / "sub/.hidden"));
        CHECK(uuid_of(editor, "box/sub/image.png") == imported.root()["uuid"].as_string());
        (void) editor.ok("history.redo");
        CHECK_FALSE(std::filesystem::exists(box));
    }

    TEST_CASE("asset_browser_panel - only the confirmed folder listing can be removed") {
        editor_test::headless_editor editor = {};
        const auto box = editor.project_directory() / "assets/box";
        REQUIRE(write_bytes(box / "plain", {}));
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        editor_test::ui_kit uiKit;
        frames(scope, panel, editor, 3);
        const auto row = listed_row("box");
        REQUIRE(row.has_value());
        const auto ask = [&] {
            click_asset_menu(editor, panel, scope, *row, asset_browser_panel::DELETE_ITEM);
            frames(scope, panel, editor, 2);
            REQUIRE(record().find("confirm") != nullptr);
        };
        const auto press = [&](ImGuiKey key) {
            ImGui::GetIO().AddKeyEvent(key, true);
            draw_frame(scope, panel, editor);
            ImGui::GetIO().AddKeyEvent(key, false);
            frames(scope, panel, editor, 3);
        };
        SUBCASE("Enter and Del are no consent, Escape cancels") {
            ask();
            CHECK(asked() == "Delete Folder");
            CHECK(says("Delete box and 1 file in it?"));
            CHECK_FALSE(label_holds("This can't be undone."));
            press(ImGuiKey_Enter);
            press(ImGuiKey_Delete);
            CHECK(record().find("confirm") != nullptr);
            press(ImGuiKey_Escape);
        }
        SUBCASE("someone added a file") {
            ask();
            REQUIRE(write_bytes(box / "another", {}));
            ImGui::ActivateItemByID(record().find("confirm")->id);
            frames(scope, panel, editor, 3);
            CHECK(std::filesystem::exists(box / "another"));
        }
        SUBCASE("opening another project drops the old question") {
            const auto other = editor.project_directory() / "second";
            editor_test::write_project(other, "second");
            REQUIRE(write_bytes(other / "assets/box/plain", {}));
            editor.trust_project(other);
            ask();
            (void) editor.ok("project.open", core::json::object({{"path", other.generic_string()}, {"discard", true}}));
            editor.pump(1);
            REQUIRE(editor.context().project()->description().name == "second");
            frames(scope, panel, editor, 3);
            CHECK(std::filesystem::exists(other / "assets/box/plain"));
        }
        SUBCASE("an over-budget folder asks for permanent removal in that same question") {
            editor.context().undo().set_size_limit(8);
            ask();
            CHECK(asked() == "Permanently Delete Folder");
            CHECK(editor_test::title_sign(asset_browser_panel::FOLDER_DIALOG_KEY) == kit::colour_token::WARNING);
            CHECK(says("Delete box and 1 file in it?"));
            const auto &why = CONJURE_REQUIRE_NOT_NULL(line_of("This folder exceeds the Undo size limit."));
            CHECK(why.text == kit::colour_token::ERR);
            CHECK(says("This can't be undone. It also clears your undo history."));
            CHECK(button_text("confirm") == "Delete");
            ImGui::ActivateItemByID(record().find("confirm")->id);
            frames(scope, panel, editor, 3);
            CHECK_FALSE(std::filesystem::exists(box));
            CHECK(record().find("confirm") == nullptr);
            CHECK(editor.context().undo().size() == 0);
            return;
        }
        CHECK(std::filesystem::exists(box / "plain"));
        CHECK(record().find("confirm") == nullptr);
    }

    TEST_CASE("asset_browser_panel - an empty folder goes at once, never its parent on another Del") {
        editor_test::headless_editor editor = {};
        const auto outer = editor.project_directory() / "assets/outer";
        std::error_code error = {};
        REQUIRE(std::filesystem::create_directories(outer / "empty", error));
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        editor_test::ui_kit uiKit;
        frames(scope, panel, editor, 3);
        open_folder(editor, panel, scope, "outer");
        const auto row = listed_row("empty");
        REQUIRE(row.has_value());
        double_click(editor, panel, scope, *row);
        open_folder(editor, panel, scope, "empty");
        REQUIRE(panel.import_folder(editor.context()) == "outer/empty");
        const auto steps = editor.context().undo().size();
        for (int index = 0; index < 2; ++index) {
            ImGui::GetIO().AddKeyEvent(ImGuiKey_Delete, true);
            draw_frame(scope, panel, editor);
            ImGui::GetIO().AddKeyEvent(ImGuiKey_Delete, false);
            frames(scope, panel, editor, 3);
            CHECK_FALSE(std::filesystem::exists(outer / "empty"));
            CHECK(record().find("confirm") == nullptr);
            CHECK(panel.import_folder(editor.context()) == "outer");
            CHECK(editor.context().undo().size() == steps + 1);
        }
        (void) editor.ok("history.undo");
        CHECK(std::filesystem::is_directory(outer / "empty"));
    }

    TEST_CASE("asset_browser_panel - the one question explains Missing Script and startup scene uses") {
        editor_test::headless_editor_options options = {};
        options.scripting = false;
        editor_test::headless_editor editor(options);
        (void) editor.create_entity("Stamp");
        (void) editor.ok("scene.save");
        (void) editor.ok("project.set_settings", core::json::object({
            {"settings", core::json::object({{"startup_scene", TEST_SCENE}})}
        }));
        (void) editor.ok("scene.close", core::json::object({{"discard", true}}));
        const auto file = test_scene_file(editor);
        const auto folder = editor.project_directory() / "assets/box";
        std::error_code error = {};
        REQUIRE(std::filesystem::create_directories(folder, error));
        {
            std::ofstream source(folder / "Stamp.cs");
            source << "namespace Game { public class Stamp : Behaviour {} }";
            REQUIRE(source.good());
        }
        auto saved = core::json::document::parse_file(file);
        CONJURE_REQUIRE_OK(saved);
        const auto script = core::json::object({{"class", "Game.Stamp"}});
        REQUIRE(saved.value().set_pointer(
          editor_test::components_pointer(saved.value().root(), 0) + "conjure.scripting.script_component",
          core::json::object({{"scripts", core::json::array({script})}})
        ));
        CONJURE_REQUIRE_OK(saved.value().write_file(file, true));
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        frames(scope, panel, editor, 3);
        SUBCASE("a script used by the saved scene") {
            const auto row = listed_row("box");
            REQUIRE(row.has_value());
            click_asset_menu(editor, panel, scope, *row, asset_browser_panel::DELETE_ITEM);
            frames(scope, panel, editor, 2);
            CHECK(says("The following file is still in use:"));
            CHECK(says("Stamp.cs"));
            CHECK(says("Used by test"));
            const auto &advice = CONJURE_REQUIRE_NOT_NULL(
              line_of("Keep or move these scripts to avoid Missing Script.")
            );
            CHECK(advice.text == kit::colour_token::ERR);
        }
        SUBCASE("the scene the project starts with") {
            const auto row = listed_row("scenes");
            REQUIRE(row.has_value());
            click_asset_menu(editor, panel, scope, *row, asset_browser_panel::DELETE_ITEM);
            frames(scope, panel, editor, 2);
            CHECK(label_holds("startup scene"));
            CHECK(label_holds("Project Settings"));
            CHECK_FALSE(label_holds("project.cnjr"));
        }
        SUBCASE("the picture of the project's icon") {
            (void) editor_test::write_tiny_png(folder / "logo.png");
            (void) editor.ok("asset.import", core::json::object({{"source", "box/logo.png"}}));
            (void) editor.ok("project.set_settings", core::json::object({
              {"settings", core::json::object({{"icon", "assets://box/logo.png"}})}
            }));
            frames(scope, panel, editor, 3);
            const auto row = listed_row("box");
            REQUIRE(row.has_value());
            click_asset_menu(editor, panel, scope, *row, asset_browser_panel::DELETE_ITEM);
            frames(scope, panel, editor, 2);
            CHECK(label_holds("logo.png"));
            CHECK(label_holds("Project Settings"));
            CHECK_FALSE(label_holds("project.cnjr"));
        }
        ImGui::ActivateItemByID(CONJURE_REQUIRE_NOT_NULL(record().find("cancel")).id);
        frames(scope, panel, editor, 2);
        CHECK(record().find("confirm") == nullptr);
        CHECK(std::filesystem::exists(folder / "Stamp.cs"));
        CHECK(std::filesystem::exists(file));
    }

    TEST_CASE("asset_browser_panel - an unused folder shows its file count without internal metadata advice") {
        editor_test::headless_editor editor = {};
        const auto file = editor_test::write_tiny_png(editor.project_directory() / "assets/folder/image.png");
        (void) editor.ok("asset.import", core::json::object({{"source", "folder/image.png"}}));
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        frames(scope, panel, editor, 3);
        const usize row = row_of(editor, panel, scope, "folder");
        click_asset_menu(editor, panel, scope, row, asset_browser_panel::DELETE_ITEM);
        frames(scope, panel, editor, 3);
        CHECK(asked() == "Delete Folder");
        CHECK(says("Delete folder and 1 file in it?"));
        CHECK(says("image.png"));
        CHECK(button_text("confirm") == "Delete");
        CHECK_FALSE(label_holds(".meta files go with the folder"));
        REQUIRE(ImGui::GetCurrentContext()->NavId == CONJURE_REQUIRE_NOT_NULL(record().find("cancel")).id);
        ImGui::GetIO().AddKeyEvent(ImGuiKey_Escape, true);
        draw_frame(scope, panel, editor);
        ImGui::GetIO().AddKeyEvent(ImGuiKey_Escape, false);
        frames(scope, panel, editor, 2);
        CHECK(record().find("confirm") == nullptr);
        CHECK(std::filesystem::exists(file));
    }

    TEST_CASE("asset_browser_panel - sidecars alone still ask before the folder goes") {
        editor_test::headless_editor editor = {};
        const auto meta = editor.project_directory() / "assets/box/old.png.meta";
        REQUIRE(write_bytes(meta, {std::byte{1}}));
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        frames(scope, panel, editor, 3);
        const auto row = listed_row("box");
        REQUIRE(row.has_value());
        click_asset_menu(editor, panel, scope, *row, asset_browser_panel::DELETE_ITEM);
        frames(scope, panel, editor, 2);
        CHECK(asked() == "Delete Folder");
        CHECK(says("Delete box?"));
        CHECK(says("The .meta files go with the folder."));
        CHECK(std::filesystem::exists(meta));
        ImGui::ActivateItemByID(CONJURE_REQUIRE_NOT_NULL(record().find("confirm")).id);
        frames(scope, panel, editor, 3);
        CHECK_FALSE(std::filesystem::exists(meta));
        (void) editor.ok("history.undo");
        CHECK(std::filesystem::exists(meta));
    }

    TEST_CASE("asset_browser_panel - a dry run is read only and later loss of Undo cannot upgrade consent") {
        editor_test::headless_editor editor = {};
        const auto root = editor.project_directory();
        const auto item = root / "assets/box/item";
        const auto undo = root / ".conjure/undo";
        REQUIRE(write_bytes(item, {std::byte{1}}));
        REQUIRE_FALSE(std::filesystem::exists(undo));
        const auto dry = editor.ok("asset.delete_folder", core::json::object({{"path", "box"}, {"dryRun", true}}));
        CHECK_FALSE(dry.root()["permanent"].as_bool(true));
        CHECK_FALSE(std::filesystem::exists(undo));
        const auto steps = editor.context().undo().size();
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        frames(scope, panel, editor, 3);
        const auto ask = [&] {
            const auto row = listed_row("box");
            REQUIRE(row.has_value());
            click_asset_menu(editor, panel, scope, *row, asset_browser_panel::DELETE_ITEM);
            frames(scope, panel, editor, 2);
            const auto &confirm = CONJURE_REQUIRE_NOT_NULL(record().find("confirm"));
            CHECK(record().text_of(confirm) == "Delete");
        };
        ask();
        REQUIRE(std::filesystem::is_directory(undo));
        const auto session = std::filesystem::directory_iterator(undo);
        REQUIRE(session != std::filesystem::directory_iterator());
        const auto occupied = session->path() / "check.tmp";
        REQUIRE(write_bytes(occupied, {std::byte{2}}));
        ImGui::ActivateItemByID(CONJURE_REQUIRE_NOT_NULL(record().find("confirm")).id);
        frames(scope, panel, editor, 3);
        CHECK(record().find("confirm") == nullptr);
        CHECK(std::filesystem::exists(item));
        CHECK(std::filesystem::exists(occupied));
        CHECK(editor.context().undo().size() == steps);
        REQUIRE(std::filesystem::remove(occupied));
        ask();
        ImGui::ActivateItemByID(CONJURE_REQUIRE_NOT_NULL(record().find("confirm")).id);
        frames(scope, panel, editor, 3);
        CHECK_FALSE(std::filesystem::exists(item));
        CHECK(editor.context().undo().size() == steps + 1);
        (void) editor.ok("history.undo");
        CHECK(std::filesystem::exists(item));
    }

#if !CONJURE_PLATFORM_WINDOWS
    TEST_CASE("asset_browser_panel - losing creation rights inside an existing session changes the next question") {
        editor_test::headless_editor editor = {};
        const auto root = editor.project_directory();
        const auto item = root / "assets/box/item";
        const auto empty = root / "assets/empty";
        REQUIRE(write_bytes(item, {std::byte{1}}));
        REQUIRE(std::filesystem::create_directory(empty));
        (void) editor.create_entity("Keep my history");
        const auto steps = editor.context().undo().size();
        REQUIRE(steps > 0);
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        frames(scope, panel, editor, 3);
        const auto ask = [&](std::string_view name, bool permanent) {
            const auto row = listed_row(name);
            REQUIRE(row.has_value());
            click_asset_menu(editor, panel, scope, *row, asset_browser_panel::DELETE_ITEM);
            frames(scope, panel, editor, 2);
            CHECK(asked() == (permanent ? "Permanently Delete Folder" : "Delete Folder"));
            CHECK(button_text("confirm") == "Delete");
            CHECK(says("This can't be undone. It also clears your undo history.") == permanent);
            CHECK(label_holds("cannot create a folder in") == permanent);
        };
        const auto answer = [&](bool confirm) {
            ImGui::ActivateItemByID(CONJURE_REQUIRE_NOT_NULL(record().find(confirm ? "confirm" : "cancel")).id);
            frames(scope, panel, editor, 3);
            CHECK(record().find("confirm") == nullptr);
        };
        ask("box", false);
        answer(false);
        const auto session = std::filesystem::directory_iterator(root / ".conjure/undo");
        REQUIRE(session != std::filesystem::directory_iterator());
        const auto marker = session->path() / "kept";
        REQUIRE(write_bytes(marker, {}));
        bool restoreAccess = false;
        {
            const editor_test::replace_blocker blocked(marker);
            if (!blocked.active()) {
                return;
            }
            const auto dry = editor.ok("asset.delete_folder", core::json::object({{"path", "box"}, {"dryRun", true}}));
            CHECK_FALSE(dry.root()["permanent"].as_bool(true));
            const auto args = core::json::object({{"path", "box"}, {"expected", dry.root()["expected"]}});
            CHECK(editor.fail("asset.delete_folder", args) == protocol_error_code::UNDO_TOO_LARGE);
            ask("box", true);
            answer(false);
            CHECK(std::filesystem::exists(item));
            ask("empty", true);
            answer(false);
            REQUIRE(std::filesystem::is_directory(empty));
            CHECK(std::filesystem::is_empty(empty));
            CHECK(editor.context().undo().size() == steps);
            SUBCASE("retry and explicitly delete the nonempty folder") {
                ask("box", true);
                answer(true);
                CHECK_FALSE(std::filesystem::exists(item.parent_path()));
                CHECK(std::filesystem::is_empty(empty));
                CHECK(editor.context().undo().size() == 0);
            }
            SUBCASE("even the empty folder requires explicit consent") {
                ask("empty", true);
                answer(true);
                CHECK_FALSE(std::filesystem::exists(empty));
                CHECK(std::filesystem::exists(item));
                CHECK(editor.context().undo().size() == 0);
            }
            SUBCASE("access comes back") {
                restoreAccess = true;
            }
        }
        CHECK(std::filesystem::exists(marker));
        if (!restoreAccess) {
            return;
        }
        ask("box", false);
        answer(true);
        CHECK_FALSE(std::filesystem::exists(item));
        CHECK(editor.context().undo().size() == steps + 1);
        (void) editor.ok("history.undo");
        CHECK(std::filesystem::exists(item));
    }

    TEST_CASE("asset_browser_panel - a readable undo root refusing new sessions offers permanent deletion once") {
        editor_test::headless_editor editor = {};
        const auto root = editor.project_directory();
        const auto item = root / "assets/box/item";
        const auto marker = root / ".conjure/undo/kept";
        REQUIRE(write_bytes(item, {std::byte{1}}));
        REQUIRE(write_bytes(marker, {}));
        const editor_test::replace_blocker blocked(marker);
        if (!blocked.active()) {
            return;
        }
        const auto dry = editor.ok("asset.delete_folder", core::json::object({{"path", "box"}, {"dryRun", true}}));
        CHECK_FALSE(dry.root()["permanent"].as_bool(true));
        const auto steps = editor.context().undo().size();
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        frames(scope, panel, editor, 3);
        const auto ask = [&] {
            const auto row = listed_row("box");
            REQUIRE(row.has_value());
            click_asset_menu(editor, panel, scope, *row, asset_browser_panel::DELETE_ITEM);
            frames(scope, panel, editor, 2);
            CHECK(asked() == "Permanently Delete Folder");
            CHECK(button_text("confirm") == "Delete");
            CHECK(label_holds("cannot make"));
            CHECK(says("This can't be undone. It also clears your undo history."));
        };
        ask();
        ImGui::ActivateItemByID(CONJURE_REQUIRE_NOT_NULL(record().find("cancel")).id);
        frames(scope, panel, editor, 3);
        CHECK(record().find("confirm") == nullptr);
        CHECK(std::filesystem::exists(item));
        CHECK(editor.context().undo().size() == steps);
        ask();
        ImGui::ActivateItemByID(CONJURE_REQUIRE_NOT_NULL(record().find("confirm")).id);
        frames(scope, panel, editor, 3);
        CHECK(record().find("confirm") == nullptr);
        CHECK_FALSE(std::filesystem::exists(item.parent_path()));
        CHECK(std::filesystem::exists(marker));
        CHECK(editor.context().undo().size() == 0);
    }
#endif

    TEST_CASE("asset_browser_panel - Del names the open scene that prevents deleting its folder") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("scene.save");
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        editor_test::ui_kit uiKit;
        frames(scope, panel, editor, 3);
        const auto row = listed_row("scenes");
        REQUIRE(row.has_value());
        click(editor, panel, scope, *row);
        const testing::log_capture logs = {};
        ImGui::GetIO().AddKeyEvent(ImGuiKey_Delete, true);
        draw_frame(scope, panel, editor);
        ImGui::GetIO().AddKeyEvent(ImGuiKey_Delete, false);
        frames(scope, panel, editor, 3);
        CHECK(logs.count(core::log_level::WARN) == 1);
        CHECK(logs.contains(core::log_level::WARN, TEST_SCENE));
        CHECK(logs.contains(core::log_level::WARN, "Open another scene before deleting this folder."));
        CHECK(record().find("confirm") == nullptr);
        CHECK(std::filesystem::is_regular_file(test_scene_file(editor)));
    }

    TEST_CASE("asset_browser_panel - unsupported folder names and linked roots give the client and Del one reason") {
        const testing::temp_directory scratch("blocked_folder");
        editor_test::headless_editor editor = {};
        const auto project = scratch.path() / "project";
        std::string name = "C#";
        std::string reason = "A folder with # in its name can't be deleted here. Rename it first.";
        auto source = editor.project_directory() / "assets";
        SUBCASE("hash") {
            REQUIRE(write_bytes(source / name / "private", {}));
        }
        SUBCASE("the assets root is a link") {
            name = "tools";
            reason = "The assets folder is a link.";
            source = scratch.path() / "shared";
            REQUIRE(write_bytes(source / name / "private", {}));
            editor_test::write_project(project, "Linked");
            REQUIRE(std::filesystem::remove(project / "assets"));
            const auto made = testing::link_folder(source, project / "assets");
            REQUIRE_MESSAGE(made.empty(), made);
            editor.trust_project(project);
            const auto where = core::json::object({{"path", project.generic_string()}, {"discard", true}});
            (void) editor.ok("project.open", where);
            editor.pump(2);
            REQUIRE(editor.ok("project.info").root()["name"].as_string() == "Linked");
        }
        const auto answer = editor.send("asset.delete_folder", core::json::object({{"path", name}, {"dryRun", true}}));
        REQUIRE_FALSE(answer.ok);
        CHECK(answer.errorMessage.find(reason) != std::string::npos);
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        editor_test::ui_kit uiKit;
        frames(scope, panel, editor, 3);
        const auto row = listed_row(name);
        REQUIRE(row.has_value());
        click(editor, panel, scope, *row);
        const testing::log_capture logs = {};
        ImGui::GetIO().AddKeyEvent(ImGuiKey_Delete, true);
        draw_frame(scope, panel, editor);
        ImGui::GetIO().AddKeyEvent(ImGuiKey_Delete, false);
        frames(scope, panel, editor, 3);
        CHECK(logs.contains(core::log_level::WARN, reason));
        CHECK(record().find("confirm") == nullptr);
        right_click(editor, panel, scope, *row);
        const auto *item = record().find(asset_browser_panel::DELETE_ITEM);
        REQUIRE(item != nullptr);
        CHECK(has_flag(item->state, kit::item_state_flags::DISABLED));
        CHECK(std::filesystem::is_regular_file(source / name / "private"));
    }

    TEST_CASE("asset_browser_panel - the root and the folder of the open scene disable Delete") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("scene.save");
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        frames(scope, panel, editor, 3);
        SUBCASE("root") {
            const auto rows = items_of(kit::widget_kind::TREE_ROW);
            REQUIRE_FALSE(rows.empty());
            right_click_at(editor, panel, scope, rows.front().bounds.centre());
        }
        SUBCASE("open scene") {
            const auto row = listed_row("scenes");
            REQUIRE(row.has_value());
            right_click(editor, panel, scope, *row);
        }
        const auto *item = record().find(asset_browser_panel::DELETE_ITEM);
        REQUIRE(item != nullptr);
        CHECK(has_flag(item->state, kit::item_state_flags::DISABLED));
        ImGui::ActivateItemByID(item->id);
        frames(scope, panel, editor, 3);
        CHECK(record().find("confirm") == nullptr);
        CHECK(std::filesystem::exists(test_scene_file(editor)));
    }

    TEST_CASE("asset_browser_panel - a used missing asset asks even when its folder is empty on disk") {
        editor_test::headless_editor editor = {};
        auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        const auto box = editor.project_directory() / "assets/box";
        const auto image = editor_test::write_tiny_png(box / "lost.png");
        const auto imported = editor.ok("asset.import", core::json::object({{"source", "box/lost.png"}}));
        const auto id = database.find_by_path("assets://box/lost.png");
        REQUIRE(id.has_value());
        (void) editor.ok("scene.save");
        const auto sprite = core::json::object({{"texture", imported.root()["uuid"]}});
        const auto components = core::json::object({{"conjure.renderer.sprite", sprite}});
        (void) editor.ok("entity.create", core::json::object({{"name", "Sky"}, {"components", components}}));
        REQUIRE(std::filesystem::remove(image));
        REQUIRE(std::filesystem::remove(box / "lost.png.meta"));
        CONJURE_REQUIRE_OK(database.mark_source_missing(*id));
        const auto steps = editor.context().undo().size();
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        frames(scope, panel, editor, 3);
        const auto row = listed_row("box");
        REQUIRE(row.has_value());
        click_asset_menu(editor, panel, scope, *row, asset_browser_panel::DELETE_ITEM);
        frames(scope, panel, editor, 3);
        CHECK(asked() == "Delete Folder");
        CHECK(says("The following file is still in use:"));
        CHECK(says("lost.png"));
        CHECK(says("Used by test"));
        CHECK(says("Some files in use are already missing."));
        CHECK(button_text("resolution") == "Choose...");
        CHECK(std::filesystem::is_directory(box));
        CHECK(database.contains(*id));
        ImGui::ActivateItemByID(CONJURE_REQUIRE_NOT_NULL(record().find("cancel")).id);
        frames(scope, panel, editor, 3);
        CHECK(record().find("confirm") == nullptr);
        CHECK(database.contains(*id));
        CHECK(editor.context().undo().size() == steps);
    }

    TEST_CASE("asset_browser_panel - a registered file link has one asset row and no folder route") {
        editor_test::headless_editor editor = {};
        const auto root = editor.project_directory();
        const auto target = editor_test::write_tiny_png(root / "outside/original.png");
        const auto link = root / "assets/linked.png";
        std::error_code error = {};
        std::filesystem::create_symlink(target, link, error);
        if (error && CONJURE_PLATFORM_WINDOWS != 0) {
            MESSAGE("A file symlink requires Windows developer mode or privilege.");
            return;
        }
        REQUIRE_FALSE(error);
        (void) editor.ok("asset.import", core::json::object({{"source", "linked.png"}}));
        const auto metadata = editor_test::read_text_file(root / "assets/linked.png.meta");
        REQUIRE_FALSE(metadata.empty());
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        frames(scope, panel, editor, 4);
        const auto named = [](const kit::record_item &item) {
            return record().text_of(item).starts_with("linked.png");
        };
        const auto rows = items_of(kit::widget_kind::TABLE_ROW);
        CHECK(std::count_if(rows.begin(), rows.end(), named) == 1);
        const auto tree = items_of(kit::widget_kind::TREE_ROW);
        CHECK(std::none_of(tree.begin(), tree.end(), named));
        const auto row = listed_row("linked.png");
        REQUIRE(row.has_value());
        right_click(editor, panel, scope, *row);
        CHECK(menu_labels().size() > 1);
        CHECK(std::filesystem::is_symlink(link));
        CHECK(std::filesystem::is_regular_file(target));
        CHECK(editor_test::read_text_file(root / "assets/linked.png.meta") == metadata);
    }

    TEST_CASE("asset_browser_panel - a link offers to remove just the link, never its target") {
        editor_test::headless_editor editor = {};
        const auto root = editor.project_directory();
        REQUIRE(write_bytes(root / "outside/private/file", {}));
        const auto made = testing::link_folder(root / "outside", root / "assets/shortcut");
        REQUIRE_MESSAGE(made.empty(), made);
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        frames(scope, panel, editor, 3);
        const auto row = listed_row("shortcut");
        REQUIRE(row.has_value());
        double_click(editor, panel, scope, *row);
        CHECK(panel.import_folder(editor.context()).empty());
        CHECK_FALSE(listed_row("private").has_value());
        click_asset_menu(editor, panel, scope, *row, asset_browser_panel::DELETE_ITEM);
        frames(scope, panel, editor, 2);
        CHECK(asked() == "Delete Folder");
        CHECK(says("Delete shortcut?"));
        CHECK(says("Only the link is removed. Its target stays."));
        ImGui::ActivateItemByID(CONJURE_REQUIRE_NOT_NULL(record().find("confirm")).id);
        frames(scope, panel, editor, 3);
        CHECK_FALSE(std::filesystem::exists(root / "assets/shortcut"));
        CHECK(std::filesystem::exists(root / "outside/private/file"));
    }

    TEST_CASE("asset_browser_panel - #418 Del deletes the selected file as its menu does, in List and in Tiles") {
        editor_test::headless_editor editor = {};
        const std::filesystem::path assets = editor.project_directory() / "assets";
        for (const std::string_view name : {"a.png", "b.png", "c.png"}) {
            (void) editor_test::write_tiny_png(assets / std::filesystem::path(name));
            (void) editor.ok("asset.import", core::json::object({{"source", name}}));
        }
        (void) editor.ok("selection.set", core::json::object({
          {"entities", core::json::array({editor.create_entity("Kept")})},
        }));
        kit::widget_kind kind = kit::widget_kind::TABLE_ROW;
        std::string_view ending = ".png";
        SUBCASE("as a list") {}
        SUBCASE("as tiles") {
            editor.context().user_settings().assetsView = assets_view::TILES;
            kind = kit::widget_kind::GRID_TILE;
            ending = "";
        }
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        editor_test::ui_kit uiKit;
        frames(scope, panel, editor, 3);
        const auto click_name = [&](std::string_view name) {
            for (const kit::record_item &item : items_of(kind)) {
                if (record().text_of(item).starts_with(name)) {
                    click_at(editor, panel, scope, item.bounds.centre());
                    return;
                }
            }
            FAIL("not listed: " << name);
        };
        const auto press_key = [&](ImGuiKey key) {
            ImGui::GetIO().AddKeyEvent(key, true);
            draw_frame(scope, panel, editor);
            ImGui::GetIO().AddKeyEvent(key, false);
            frames(scope, panel, editor, 3);
        };
        const auto there = [&](std::string_view name) {
            return std::filesystem::exists(assets / std::filesystem::path(name));
        };
        // Nothing selected, then a folder: nothing is sent.
        const usize steps = editor.context().undo().size();
        press_key(ImGuiKey_Delete);
        click_name("scenes");
        REQUIRE(panel.selected_path() == "assets://scenes");
        press_key(ImGuiKey_Delete);
        CHECK(editor.context().undo().size() == steps);
        CHECK(std::filesystem::is_directory(assets / "scenes"));

        // The file the arrows moved to, not the one clicked before; the entity selected in the scene stays.
        click_name(std::string("a") + std::string(ending));
        REQUIRE(panel.selected_path() == "assets://a.png");
        press_key(kind == kit::widget_kind::TABLE_ROW ? ImGuiKey_DownArrow : ImGuiKey_RightArrow);
        CHECK(panel.selected_path() == "assets://b.png");
        press_key(ImGuiKey_Delete);
        CHECK(there("a.png"));
        CHECK_FALSE(there("b.png"));
        CHECK(editor.context().undo().size() == steps + 1);
        CHECK(editor.scene().roots().size() == 1);
        // A second Del never takes the next file, which moved into its place.
        press_key(ImGuiKey_Delete);
        CHECK(there("a.png"));
        CHECK(there("c.png"));
        CHECK(editor.context().undo().size() == steps + 1);
        (void) editor.ok("history.undo");
        frames(scope, panel, editor, 3);
        CHECK(there("b.png"));

        // While the filter is typed, Del is the text's.
        click_name(std::string("a") + std::string(ending));
        const kit::record_item *filter = record().find(std::format("##{}", asset_browser_panel::FILTER_KEY));
        REQUIRE(filter != nullptr);
        click_at(editor, panel, scope, filter->bounds.centre());
        kit_test::type_text("a");
        frames(scope, panel, editor, 2);
        press_key(ImGuiKey_Home);
        REQUIRE(uiKit.kit().edits().buffer() == "a");
        REQUIRE(panel.selected_path() == "assets://a.png");
        press_key(ImGuiKey_Delete);
        CHECK(uiKit.kit().edits().buffer().empty());
        CHECK(there("a.png"));
        press_key(ImGuiKey_Escape);

        // The folders' tree has the keyboard: the selected file is not its.
        click_name(std::string("a") + std::string(ending));
        REQUIRE(panel.selected_path() == "assets://a.png");
        for (const kit::record_item &item : items_of(kit::widget_kind::TREE_ROW)) {
            if (record().text_of(item) == "assets") {
                click_at(editor, panel, scope, item.bounds.centre());
                break;
            }
        }
        press_key(ImGuiKey_Delete);
        CHECK(there("a.png"));

        // The menu names the key.
        for (const kit::record_item &item : items_of(kind)) {
            if (record().text_of(item).starts_with("a")) {
                right_click_at(editor, panel, scope, item.bounds.centre());
                break;
            }
        }
        const kit::record_item *remove = record().find(asset_browser_panel::DELETE_ITEM);
        REQUIRE(remove != nullptr);
        CHECK(record().text_of(*remove) == "Delete Del");
    }

    TEST_CASE("asset_browser_panel - #418 Del, Down, Del skips no file, in List and in Tiles") {
        editor_test::headless_editor editor = {};
        const std::filesystem::path assets = editor.project_directory() / "assets";
        for (const std::string_view name : {"a.png", "b.png", "c.png", "d.png"}) {
            (void) editor_test::write_tiny_png(assets / std::filesystem::path(name));
            (void) editor.ok("asset.import", core::json::object({{"source", name}}));
        }
        kit::widget_kind kind = kit::widget_kind::TABLE_ROW;
        ImGuiKey next = ImGuiKey_DownArrow;
        SUBCASE("as a list") {}
        SUBCASE("as tiles") {
            editor.context().user_settings().assetsView = assets_view::TILES;
            kind = kit::widget_kind::GRID_TILE;
            next = ImGuiKey_RightArrow;
        }
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        editor_test::ui_kit uiKit;
        frames(scope, panel, editor, 3);
        const auto press_key = [&](ImGuiKey key) {
            ImGui::GetIO().AddKeyEvent(key, true);
            draw_frame(scope, panel, editor);
            ImGui::GetIO().AddKeyEvent(key, false);
            frames(scope, panel, editor, 3);
        };
        const auto there = [&](std::string_view name) {
            return std::filesystem::exists(assets / std::filesystem::path(name));
        };
        for (const kit::record_item &item : items_of(kind)) {
            if (record().text_of(item).starts_with("b")) {
                click_at(editor, panel, scope, item.bounds.centre());
                break;
            }
        }
        REQUIRE(panel.selected_path() == "assets://b.png");
        press_key(ImGuiKey_Delete);
        REQUIRE_FALSE(there("b.png"));
        press_key(next);
        CHECK(panel.selected_path() == "assets://c.png");
        press_key(ImGuiKey_Delete);
        CHECK_FALSE(there("c.png"));
        CHECK(there("a.png"));
        CHECK(there("d.png"));
        // The last file goes: Up selects the one before it.
        press_key(next);
        REQUIRE(panel.selected_path() == "assets://d.png");
        press_key(ImGuiKey_Delete);
        CHECK_FALSE(there("d.png"));
        press_key(ImGuiKey_UpArrow);
        CHECK(panel.selected_path() == "assets://a.png");
    }

    TEST_CASE("asset_browser_panel - #418 a right click takes the keyboard from the Hierarchy to its row") {
        editor_test::headless_editor editor = {};
        const std::filesystem::path assets = editor.project_directory() / "assets";
        (void) editor_test::write_tiny_png(assets / "a.png");
        (void) editor.ok("asset.import", core::json::object({{"source", "a.png"}}));
        const std::string entity = editor.create_entity("Kept");
        (void) editor.ok("selection.set", core::json::object({{"entities", core::json::array({entity})}}));
        asset_browser_panel panel = {};
        hierarchy_panel hierarchy = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        editor_test::ui_kit uiKit;
        const auto both = [&](int count) {
            for (int index = 0; index < count; ++index) {
                panel.update(editor.context());
                hierarchy.update(editor.context());
                scope.begin_frame();
                {
                    const editor_test::kit_frame kitFrame(editor.context());
                    ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f), ImGuiCond_Always);
                    ImGui::SetNextWindowSize(ImVec2(900.0f, 500.0f), ImGuiCond_Always);
                    panel.draw(editor.context());
                    ImGui::SetNextWindowPos(ImVec2(920.0f, 0.0f), ImGuiCond_Always);
                    ImGui::SetNextWindowSize(ImVec2(340.0f, 500.0f), ImGuiCond_Always);
                    hierarchy.draw(editor.context());
                }
                scope.end_frame();
            }
        };
        const auto centre_of = [&](kit::widget_kind kind, std::string_view name) {
            for (const kit::record_item &item : items_of(kind)) {
                if (record().text_of(item).starts_with(name)) {
                    return item.bounds.centre();
                }
            }
            FAIL("not listed: " << name);
            return math::vec2(0.0f, 0.0f);
        };
        // A new window draws nothing in its first frame, and a panel without a tree has no folder to wait for.
        both(2);
        REQUIRE(editor_test::step_until([&] { both(1); }, [&] { return lists_disk_folders(editor); }));
        both(1);
        const math::vec2 kept = centre_of(kit::widget_kind::TREE_ROW, "Kept");
        scope.set_mouse(kept, false);
        both(1);
        scope.set_mouse(kept, true);
        both(1);
        scope.set_mouse(kept, false);
        both(2);
        const auto keyboard_in = [](std::string_view name) {
            const ImGuiWindow *window = ImGui::GetCurrentContext()->NavWindow;
            return window != nullptr && std::string_view(window->RootWindow->Name).find(name) != std::string_view::npos;
        };
        REQUIRE(keyboard_in("Hierarchy"));
        scope.set_mouse(centre_of(kit::widget_kind::TABLE_ROW, "a.png"), false);
        both(1);
        ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Right, true);
        both(1);
        ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Right, false);
        both(2);
        REQUIRE(record().find(asset_browser_panel::DELETE_ITEM) != nullptr);
        const auto press_key = [&](ImGuiKey key) {
            ImGui::GetIO().AddKeyEvent(key, true);
            both(1);
            ImGui::GetIO().AddKeyEvent(key, false);
            both(3);
        };
        press_key(ImGuiKey_Escape);
        REQUIRE(record().find(asset_browser_panel::DELETE_ITEM) == nullptr);
        CHECK(keyboard_in("Assets"));
        press_key(ImGuiKey_Delete);
        CHECK_FALSE(std::filesystem::exists(assets / "a.png"));
        CHECK(editor.scene().roots().size() == 1);
    }

    TEST_CASE("asset_browser_panel - #418 Del on the open scene asks as the menu does") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("scene.save");
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        frames(scope, panel, editor, 2);
        click(editor, panel, scope, row_of(editor, panel, scope, "scenes/test.scene.json"));
        ImGui::GetIO().AddKeyEvent(ImGuiKey_Delete, true);
        draw_frame(scope, panel, editor);
        ImGui::GetIO().AddKeyEvent(ImGuiKey_Delete, false);
        frames(scope, panel, editor, 3);
        // The project starts in this scene, so the question is about that use as well.
        CHECK(record().find(asset_browser_panel::FOLDER_DIALOG_KEY) != nullptr);
        CHECK(asked() == "Delete File");
        CHECK(says("Used by Project Settings"));
        CHECK(says("The open scene closes."));
        CHECK(button_text("confirm") == "Delete");
        CHECK(CONJURE_REQUIRE_NOT_NULL(record().find("confirm")).has(kit::item_state_flags::DISABLED));
        CHECK(editor.context().has_scene());
        CHECK(std::filesystem::exists(test_scene_file(editor)));
    }

    TEST_CASE("asset_browser_panel - #418 a drop takes the keyboard from Assets, so Del there deletes no file") {
        editor_test::headless_editor editor = {};
        make_prefab(editor);
        const std::string prefab = uuid_of(editor, "prefabs/cell.prefab.json");
        imgui_frame_scope scope(math::vec2(1100.0f, 650.0f));
        editor_test::ui_kit uiKit;
        const auto keyboard_window = [] {
            const ImGuiWindow *window = ImGui::GetCurrentContext()->NavWindow;
            REQUIRE(window != nullptr);
            return std::string_view(window->RootWindow->Name);
        };
        SUBCASE("the Hierarchy's rows") {
            hierarchy_panel panel = {};
            editor_ui_test::drop_asset(editor, panel, scope, prefab, math::vec2(150.0f, 420.0f));
            CHECK(keyboard_window().find("Hierarchy") != std::string_view::npos);
        }
        SUBCASE("the Hierarchy without a scene") {
            (void) editor.ok("scene.close", core::json::object({{"discard", true}}));
            hierarchy_panel panel = {};
            editor_ui_test::drop_asset(editor, panel, scope, prefab, math::vec2(150.0f, 420.0f));
            CHECK(keyboard_window().find("Hierarchy") != std::string_view::npos);
        }
        SUBCASE("the Scene's picture") {
            viewport_panel panel = {};
            editor_ui_test::drop_asset(editor, panel, scope, prefab, math::vec2(490.0f, 380.0f));
            CHECK(keyboard_window().find("Scene") != std::string_view::npos);
        }
    }

    TEST_CASE("asset_browser_panel - an audio clip's menu changes its kind, music or sound, as one undo step") {
        editor_test::headless_editor editor = {};
        (void) editor_test::write_silent_wav(editor.project_directory() / "assets" / "clip.wav", 0.1);
        (void) editor.ok("asset.import", core::json::object({{"source", "clip.wav"}}));
        // "" while nobody chose one.
        const auto chosen = [&editor] {
            const core::json::document info = editor.ok("asset.info", core::json::object({{"asset", "clip.wav"}}));
            return std::string(info.root()["settings"]["kind"].as_string());
        };
        CHECK(chosen().empty());
        editor.context().user_settings().assetsView = assets_view::TILES;
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        const auto clip_at = [] {
            for (const kit::record_item &tile : items_of(kit::widget_kind::GRID_TILE)) {
                if (record().text_of(tile) == "clip") {
                    return tile.bounds.centre();
                }
            }
            FAIL("no tile for the clip");
            return math::vec2(0.0f, 0.0f);
        };
        const auto close_menu = [&] {
            ImGui::GetIO().AddKeyEvent(ImGuiKey_Escape, true);
            frames(scope, panel, editor, 1);
            ImGui::GetIO().AddKeyEvent(ImGuiKey_Escape, false);
            frames(scope, panel, editor, 2);
        };
        // The two kinds' icons are different drawings, so a frame with one has not as many vertices as with the other.
        const auto vertices = [&] {
            scope.set_mouse(math::vec2(1200.0f, 700.0f), false);
            frames(scope, panel, editor, 3);
            return ImGui::GetDrawData()->TotalVtxCount;
        };
        // Frames until the clip's menu offers 'item' (the kind is read by a job); the menu stays open.
        const auto open_menu_with = [&](std::string_view item) {
            REQUIRE(editor_test::step_until([&] {
                close_menu();
                right_click_at(editor, panel, scope, clip_at());
            }, [&] {
                const std::vector<std::string> labels = menu_labels();
                return std::find(labels.begin(), labels.end(), item) != labels.end();
            }));
            CHECK(menu_labels() == std::vector<std::string>{
              "Properties", "Rename F2", "Cut Ctrl+X", "Duplicate Ctrl+D", "Reimport", std::string(item),
              REVEAL_LABEL, "Copy Path", "Copy Relative Path", "Copy UUID", "Delete Del",
            });
        };
        frames(scope, panel, editor, 3);
        open_menu_with("Change to music");
        close_menu();
        const int asSound = vertices();
        const usize steps = editor.context().undo().size();
        open_menu_with("Change to music");
        ImGui::ActivateItemByID(record().find(asset_browser_panel::CLIP_KIND_ITEM)->id);
        frames(scope, panel, editor, 3);
        CHECK(chosen() == "music");
        REQUIRE(editor.context().undo().size() == steps + 1);
        CHECK(editor.context().undo().entries().back()->label == "Change 'clip.wav' to music");
        // Any other change of the settings in place has the general words.
        const core::json::document both = core::json::object({{"kind", "music"}, {"normalize", true}});
        (void) editor.ok("asset.import", core::json::object({{"source", "clip.wav"}, {"options", both}}));
        CHECK(editor.context().undo().entries().back()->label == "Change import settings of 'clip.wav'");
        (void) editor.ok("history.undo");
        // The menu now offers the way back; a reimport keeps the choice.
        open_menu_with("Change to sound");
        close_menu();
        CHECK(vertices() != asSound);
        (void) editor.ok("asset.reimport", core::json::object({{"asset", "clip.wav"}}));
        CHECK(chosen() == "music");
        // Undone, nobody has chosen.
        (void) editor.ok("history.undo");
        CHECK(chosen().empty());
        open_menu_with("Change to music");
        close_menu();
        CHECK(vertices() == asSound);
    }

    TEST_CASE("asset_browser_panel - Tiles shows the open folder as tiles, which select, open and have the menu of "
      "the list's rows") {
        editor_test::headless_editor editor = {};
        make_prefab(editor);
        (void) editor_test::write_tiny_png(editor.project_directory() / "assets" / "one.png");
        (void) editor.ok("asset.import", core::json::object({{"source", "one.png"}}));
        (void) editor_test::write_tiny_png(editor.project_directory() / "assets" / "two.png");
        (void) editor.ok("asset.import", core::json::object({{"source", "two.png"}}));
        (void) editor.ok("scene.save_as", core::json::object({{"path", "scenes/other"}}));
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        capture_clipboard();
        editor_test::ui_kit uiKit;
        frames(scope, panel, editor, 2);
        // A list until the switch is pressed; the choice is the user's settings'.
        CHECK(items_of(kit::widget_kind::GRID_TILE).empty());
        const auto press_view = [&](std::string_view label) {
            for (const kit::record_item &item : items_of(kit::widget_kind::TOGGLE)) {
                if (record().text_of(item) == label) {
                    ImGui::ActivateItemByID(item.id);
                    frames(scope, panel, editor, 2);
                    return;
                }
            }
            FAIL("no switch named " << label);
        };
        press_view("Tiles");
        CHECK(editor.context().user_settings().assetsView == assets_view::TILES);
        CHECK(items_of(kit::widget_kind::TABLE_ROW).empty());
        const auto captions = [] {
            std::vector<std::string> names = {};
            for (const kit::record_item &tile : items_of(kit::widget_kind::GRID_TILE)) {
                names.emplace_back(record().text_of(tile));
            }
            return names;
        };
        CHECK(captions() == std::vector<std::string>{"prefabs", "scenes", "one", "two"});
        CHECK(panel.rows_drawn() == 4);
        const auto tile_at = [&](std::string_view caption) {
            for (const kit::record_item &tile : items_of(kit::widget_kind::GRID_TILE)) {
                if (record().text_of(tile) == caption) {
                    return tile;
                }
            }
            FAIL("no tile named " << caption);
            return kit::record_item{};
        };
        const auto click_tile = [&](std::string_view caption, int clicks) {
            const math::vec2 at = tile_at(caption).bounds.centre();
            scope.set_mouse(at, false);
            draw_frame(scope, panel, editor);
            for (int index = 0; index < clicks; ++index) {
                scope.set_mouse(at, true);
                draw_frame(scope, panel, editor);
                scope.set_mouse(at, false);
                draw_frame(scope, panel, editor);
            }
            frames(scope, panel, editor, 30);
        };
        // A click selects.
        click_tile("one", 1);
        CHECK(panel.selected_path() == "assets://one.png");
        scope.set_mouse(math::vec2(1200.0f, 700.0f), false);
        frames(scope, panel, editor, 2);
        CHECK(tile_at("one").fill == kit::colour_token::ACCENT_SOFT);
        CHECK(tile_at("two").fill == kit::colour_token::CLEAR);
        // The menu is the list's, and it is the clicked asset's.
        right_click_at(editor, panel, scope, tile_at("two").bounds.centre());
        CHECK(panel.selected_path() == "assets://two.png");
        CHECK(menu_labels() == std::vector<std::string>{
          "Properties", "Rename F2", "Cut Ctrl+X", "Duplicate Ctrl+D", "Reimport",
          REVEAL_LABEL, "Copy Path", "Copy Relative Path", "Copy UUID", "Delete Del",
        });
        ImGui::ActivateItemByID(record().find(asset_browser_panel::COPY_UUID_ITEM)->id);
        frames(scope, panel, editor, 2);
        CHECK(std::string_view(ImGui::GetClipboardText()) == uuid_of(editor, "two.png"));
        // A folder offers Delete only.
        right_click_at(editor, panel, scope, tile_at("scenes").bounds.centre());
        CHECK(menu_labels() == std::vector<std::string>{
          "Rename F2", "Cut Ctrl+X", "Duplicate Ctrl+D", REVEAL_LABEL,
          "Copy Path", "Copy Relative Path", "Copy UUID", "Delete Del",
        });
        ImGui::ClosePopupsExceptModals();
        frames(scope, panel, editor, 2);
        CHECK(menu_labels().empty());
        // A double click opens a folder, then a scene (asked of the workspace) in it.
        click_tile("scenes", 2);
        CHECK(captions() == std::vector<std::string>{"other", "test"});
        click_tile("test", 2);
        CHECK(panel.take_open_scene_request() == std::optional<std::string>(std::string(TEST_SCENE)));
        // Enter opens the tile the keyboard is on.
        ImGui::GetIO().AddKeyEvent(ImGuiKey_Enter, true);
        draw_frame(scope, panel, editor);
        ImGui::GetIO().AddKeyEvent(ImGuiKey_Enter, false);
        frames(scope, panel, editor, 2);
        CHECK(panel.take_open_scene_request() == std::optional<std::string>(std::string(TEST_SCENE)));
        press_view("List");
        CHECK(items_of(kit::widget_kind::GRID_TILE).empty());
        CHECK(listed_row("test.scene.json").has_value());
    }

    TEST_CASE("asset_browser_panel - a tile's menu closes when its asset goes, and never acts on another") {
        editor_test::headless_editor editor = {};
        for (const std::string_view name : {"a.png", "b.png"}) {
            (void) editor_test::write_tiny_png(editor.project_directory() / "assets" / name);
            (void) editor.ok("asset.import", core::json::object({{"source", name}}));
        }
        editor.context().user_settings().assetsView = assets_view::TILES;
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        capture_clipboard();
        editor_test::ui_kit uiKit;
        frames(scope, panel, editor, 2);
        const auto tile_point = [](std::string_view caption) {
            for (const kit::record_item &tile : items_of(kit::widget_kind::GRID_TILE)) {
                if (record().text_of(tile) == caption) {
                    return tile.bounds.centre();
                }
            }
            FAIL("no tile named " << caption);
            return math::vec2(0.0f);
        };
        right_click_at(editor, panel, scope, tile_point("b"));
        REQUIRE_FALSE(menu_labels().empty());
        // A tile before it goes: the menu stays with b.
        (void) editor.ok("asset.delete", core::json::object({{"asset", uuid_of(editor, "a.png")}}));
        frames(scope, panel, editor, 2);
        REQUIRE_FALSE(menu_labels().empty());
        const std::string uuid = uuid_of(editor, "b.png");
        ImGui::ActivateItemByID(record().find(asset_browser_panel::COPY_UUID_ITEM)->id);
        frames(scope, panel, editor, 2);
        CHECK(std::string_view(ImGui::GetClipboardText()) == uuid);
        right_click_at(editor, panel, scope, tile_point("b"));
        REQUIRE_FALSE(menu_labels().empty());
        (void) editor.ok("asset.delete", core::json::object({{"asset", uuid}}));
        frames(scope, panel, editor, 2);
        CHECK(menu_labels().empty());
    }

    TEST_CASE("asset_browser_panel - a tile has its type's band and large icon, a folder no band") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("scene.save");
        (void) editor_test::write_tiny_png(editor.project_directory() / "assets" / "one.png");
        (void) editor.ok("asset.import", core::json::object({{"source", "one.png"}}));
        editor.context().user_settings().assetsView = assets_view::TILES;
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        scope.set_mouse(math::vec2(1200.0f, 700.0f), false);
        frames(scope, panel, editor, 2);
        const auto bounds_of = [](std::string_view caption) {
            for (const kit::record_item &item : items_of(kit::widget_kind::GRID_TILE)) {
                if (record().text_of(item) == caption) {
                    return item.bounds;
                }
            }
            FAIL("no tile named " << caption);
            return kit::rect{};
        };
        CHECK(vertices_of(kit::colour_token::BAND_TEXTURE, bounds_of("one")) > 0);
        CHECK(vertices_of(kit::colour_token::STRONG, bounds_of("one")) > 0);
        CHECK(vertices_of(kit::colour_token::WARNING, bounds_of("one")) == 0);
        CHECK(vertices_of(kit::colour_token::BAND_TEXTURE, bounds_of("scenes")) == 0);
        CHECK(vertices_of(kit::colour_token::STRONG, bounds_of("scenes")) > 0);
    }

    TEST_CASE("asset_browser_panel - a filter's tiles say which folder each lies in, and only then") {
        editor_test::headless_editor editor = {};
        for (const std::string_view path : {"cell.png", "textures/cell.png", "textures/ui/cell.png"}) {
            (void) editor_test::write_tiny_png(editor.project_directory() / "assets" / std::filesystem::path(path));
            (void) editor.ok("asset.import", core::json::object({{"source", path}}));
        }
        editor.context().user_settings().assetsView = assets_view::TILES;
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        frames(scope, panel, editor, 2);
        const auto texts = [] {
            std::vector<std::string> found = {};
            for (const kit::record_item &item : items_of(kit::widget_kind::GRID_TILE)) {
                found.emplace_back(record().text_of(item));
            }
            return found;
        };
        const f32 plain = items_of(kit::widget_kind::GRID_TILE).front().bounds.height();
        CHECK(texts().back() == "cell");
        type_filter(editor, panel, scope, "cell");
        CHECK(texts() == std::vector<std::string>{"cell", "cell textures", "cell textures/ui"});
        CHECK(items_of(kit::widget_kind::GRID_TILE).front().bounds.height() > plain);
    }

    TEST_CASE("asset_browser_panel - a switch of the view brings the selected row into view, or goes to the top") {
        editor_test::headless_editor editor = {};
        const std::filesystem::path assets = editor.project_directory() / "assets";
        for (int index = 0; index < 120; ++index) {
            (void) editor_test::write_tiny_png(assets / "many" / std::format("a{:03}.png", index));
            (void) editor_test::write_tiny_png(assets / "other" / std::format("b{:03}.png", index));
        }
        CONJURE_REQUIRE_OK(editor.context().asset_database()->scan());
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        frames(scope, panel, editor, 2);
        const auto press_view = [&](std::string_view label) {
            for (const kit::record_item &item : items_of(kit::widget_kind::TOGGLE)) {
                if (record().text_of(item) == label) {
                    ImGui::ActivateItemByID(item.id);
                    frames(scope, panel, editor, 4);
                    return;
                }
            }
            FAIL("no switch named " << label);
        };
        const auto open_folder = [&](std::string_view name) {
            for (const kit::record_item &item : items_of(kit::widget_kind::TREE_ROW)) {
                if (record().text_of(item) == name) {
                    const math::vec2 at = item.bounds.centre();
                    for (const bool down : {false, true, false}) {
                        scope.set_mouse(at, down);
                        draw_frame(scope, panel, editor);
                    }
                    frames(scope, panel, editor, 2);
                    return;
                }
            }
            FAIL("no folder named " << name);
        };
        const auto shows = [](kit::widget_kind kind, std::string_view text) {
            const std::vector<kit::record_item> items = items_of(kind);
            return std::any_of(items.begin(), items.end(), [text](const kit::record_item &item) {
                return record().text_of(item).starts_with(text) && item.bounds.min.y > 50.0f &&
                  item.bounds.max.y <= 500.0f;
            });
        };
        const auto wheel = [&](f32 lines) {
            scope.set_mouse(math::vec2(600.0f, 300.0f), false);
            draw_frame(scope, panel, editor);
            ImGui::GetIO().AddMouseWheelEvent(0.0f, lines);
            frames(scope, panel, editor, 30);
        };
        open_folder("many");
        press_view("Tiles");
        REQUIRE(shows(kit::widget_kind::GRID_TILE, "a000"));
        // Far down in the tiles, then another folder in the list: the tiles come back at its top.
        wheel(-200.0f);
        REQUIRE(shows(kit::widget_kind::GRID_TILE, "a119"));
        press_view("List");
        open_folder("other");
        press_view("Tiles");
        CHECK(shows(kit::widget_kind::GRID_TILE, "b000"));
        // A tile chosen at the end is there in the list too, and back again.
        wheel(-200.0f);
        const std::vector<kit::record_item> tiles = items_of(kit::widget_kind::GRID_TILE);
        const auto last = std::find_if(tiles.begin(), tiles.end(), [](const kit::record_item &item) {
            return record().text_of(item) == "b119";
        });
        REQUIRE(last != tiles.end());
        const math::vec2 at = last->bounds.centre();
        for (const bool down : {false, true, false}) {
            scope.set_mouse(at, down);
            draw_frame(scope, panel, editor);
        }
        REQUIRE(panel.selected_path() == "assets://other/b119.png");
        press_view("List");
        CHECK(shows(kit::widget_kind::TABLE_ROW, "b119.png"));
        wheel(200.0f);
        REQUIRE_FALSE(shows(kit::widget_kind::TABLE_ROW, "b119.png"));
        press_view("Tiles");
        CHECK(shows(kit::widget_kind::GRID_TILE, "b119"));
    }

    TEST_CASE("asset_browser_panel - a tile whose file is gone is dimmed, marked and says so in its tooltip") {
        editor_test::headless_editor editor = {};
        (void) editor_test::write_tiny_png(editor.project_directory() / "assets" / "gone.png");
        (void) editor.ok("asset.import", core::json::object({{"source", "gone.png"}}));
        std::error_code failure = {};
        REQUIRE(std::filesystem::remove(editor.project_directory() / "assets" / "gone.png", failure));
        CONJURE_REQUIRE_OK(editor.context().asset_database()->scan());
        editor.context().user_settings().assetsView = assets_view::TILES;
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        frames(scope, panel, editor, 2);
        const std::vector<kit::record_item> tiles = items_of(kit::widget_kind::GRID_TILE);
        const auto tile = std::find_if(tiles.begin(), tiles.end(), [](const kit::record_item &item) {
            return record().text_of(item) == "gone";
        });
        REQUIRE(tile != tiles.end());
        CHECK(tile->text == kit::colour_token::DIMMED_TEXT);
        CHECK(vertices_of(kit::colour_token::WARNING, tile->bounds) > 0);
        scope.set_mouse(tile->bounds.centre(), false);
        frames(scope, panel, editor, 40);
        CHECK(label_holds("Missing source: assets://gone.png"));
    }

    TEST_CASE("asset_browser_panel - the chosen view goes to the user settings file only when the context keeps the "
      "UI's state") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("scene.save");
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        frames(scope, panel, editor, 2);
        const auto press_view = [&](std::string_view label) {
            for (const kit::record_item &item : items_of(kit::widget_kind::TOGGLE)) {
                if (record().text_of(item) == label) {
                    ImGui::ActivateItemByID(item.id);
                    frames(scope, panel, editor, 2);
                    return;
                }
            }
            FAIL("no switch named " << label);
        };
        const std::filesystem::path &config = editor.context().user_config_directory();
        press_view("Tiles");
        CHECK(load_user_settings(config).settings.assetsView == assets_view::LIST);
        press_view("List");
        editor.context().set_keeps_column_widths(true);
        press_view("Tiles");
        CHECK(load_user_settings(config).settings.assetsView == assets_view::TILES);
    }

    TEST_CASE("asset_browser_panel - asset placement carries a row's uuid until release without opening its scene") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("scene.save");
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        frames(scope, panel, editor, 2);
        const math::vec2 from = row_point(row_of(editor, panel, scope, "scenes/test.scene.json"));
        scope.set_mouse(from, false);
        draw_frame(scope, panel, editor);
        scope.set_mouse(from, true);
        draw_frame(scope, panel, editor);
        scope.set_mouse(from + math::vec2(0.0f, 40.0f), true);
        frames(scope, panel, editor, 2);
        // Both targets now take asset drags. Hovering with a scene file never opens it.
        CHECK(ImGui::GetDragDropPayload() != nullptr);
        CHECK(kit::dragged_tile() == uuid_of(editor, TEST_SCENE));
        CHECK_FALSE(label_holds(TEST_SCENE));
        scope.set_mouse(from + math::vec2(0.0f, 40.0f), false);
        frames(scope, panel, editor, 2);
        CHECK(ImGui::GetDragDropPayload() == nullptr);
        CHECK_FALSE(kit::dragged_tile().has_value());
        CHECK(editor.context().scene_path() == TEST_SCENE);
    }

    TEST_CASE("asset_browser_panel - asset placement refuses scenes and needs renderer support for pictures") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("scene.save");
        (void) editor_test::write_tiny_png(editor.project_directory() / "assets" / "ivy.png");
        (void) editor.ok("asset.import", core::json::object({{"source", "ivy.png"}}));
        hierarchy_panel panel = {};
        imgui_frame_scope scope(math::vec2(1100.0f, 650.0f));
        editor_test::ui_kit uiKit;
        const usize steps = editor.context().undo().size();
        const usize roots = editor.scene().roots().size();
        for (std::string_view path : {std::string_view(TEST_SCENE), std::string_view("ivy.png")}) {
            const testing::log_capture logs;
            const auto id = uuid_of(editor, path);
            editor_ui_test::drop_asset(editor, panel, scope, id, math::vec2(170.0f, 380.0f));
            CHECK(editor.context().scene_path() == TEST_SCENE);
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
            if (path == "ivy.png") {
                CHECK_FALSE(logs.contains(core::log_level::WARN, "cannot be placed in a scene"));
                REQUIRE(editor.scene().roots().size() == roots + 1);
                CHECK(editor.context().undo().size() == steps + 1);
                REQUIRE(editor.context().selection().size() == 1);
                const auto selected = editor.context().selection().primary();
                CHECK(editor.scene().find_guid(selected) == editor.scene().roots().back().entity);
                const auto info = editor.ok("entity.get", core::json::object({{"entity", selected.to_string()}}));
                CHECK(info.root()["name"].as_string() == "ivy");
                const auto components = info.root()["components"];
                const auto sprite = components["conjure.renderer.sprite"];
                CHECK(sprite["texture"].as_string() == id);
                CHECK(sprite["size"][0].as_f32() == doctest::Approx(0.02f));
                CHECK(sprite["size"][1].as_f32() == doctest::Approx(0.02f));
                CHECK_FALSE(components.contains("conjure.renderer.sprite_animation"));
                continue;
            }
#endif
            CHECK(logs.contains(core::log_level::WARN, "cannot be placed in a scene"));
            CHECK(editor.scene().roots().size() == roots);
            CHECK(editor.context().undo().size() == steps);
        }
    }

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    TEST_CASE("asset_browser_panel - a waiting picture checks the source and importer again on delivery") {
        editor_test::headless_editor editor(editor_test::one_worker_options());
        auto &context = editor.context();
        auto &database = CONJURE_REQUIRE_NOT_NULL(context.asset_database());
        auto &imports = context.imports();
        editor_test::put_off_pictures(editor, 1);
        const auto id = database.find_by_path("assets://picture_0.png");
        REQUIRE(id.has_value());
        REQUIRE(imports.needs_imports(*id));
        const usize steps = context.undo().size();
        {
            hierarchy_panel panel = {};
            imgui_frame_scope scope(math::vec2(1100.0f, 650.0f));
            editor_test::ui_kit uiKit;
            editor_ui_test::drop_asset(editor, panel, scope, id->to_string(), math::vec2(150.0f, 420.0f));
        }
        REQUIRE(imports.has_waiting_action());
        CHECK(editor.scene().roots().empty());
        CHECK(context.undo().size() == steps);
        // Finish the cook but hold back delivery while a client is busy. The receiving panel is gone.
        imports.tick(true);
        REQUIRE_FALSE(imports.needs_imports(*id));
        REQUIRE(imports.has_waiting_action());
        const testing::log_capture logs;
        bool shouldPlace = false;
        bool changedType = false;
        SUBCASE("the cooked picture still matches") {
            shouldPlace = true;
        }
        SUBCASE("another file replaced the picture") {
            CONJURE_REQUIRE_OK(context.filesystem().write_text_file("assets://picture_0.png", "changed"));
        }
        SUBCASE("the picture disappeared") {
            std::error_code failure = {};
            REQUIRE(std::filesystem::remove(editor.project_directory() / "assets" / "picture_0.png", failure));
        }
        SUBCASE("the sidecar is being edited") {
            editor_test::write_file_with_folders(editor.project_directory() / "assets" / "picture_0.png.meta", "{");
        }
        SUBCASE("another importer took the same id") {
            changedType = true;
            auto meta = database.read_meta(*id);
            CONJURE_REQUIRE_OK(meta);
            meta.value().importerId = "absent.plugin";
            CONJURE_REQUIRE_OK(database.write_meta(*id, meta.value()));
        }
        imports.tick(false);
        REQUIRE_FALSE(imports.has_waiting_action());
        imports.tick(false);
        if (shouldPlace) {
            REQUIRE(editor.scene().roots().size() == 1);
            CHECK(context.undo().size() == steps + 1);
            REQUIRE(context.selection().size() == 1);
            CHECK(editor.scene().find_guid(context.selection().primary()) == editor.scene().roots().front().entity);
        } else {
            CHECK(editor.scene().roots().empty());
            CHECK(context.selection().empty());
            CHECK(context.undo().size() == steps);
            if (changedType) {
                CHECK(imports.take_refusal().starts_with("The asset changed type"));
            } else {
                CHECK(logs.contains(core::log_level::WARN, "entity.create failed"));
            }
        }
    }

    TEST_CASE("asset_browser_panel - a record lost during a drag is named on release") {
        editor_test::headless_editor editor = {};
        auto &context = editor.context();
        auto &database = CONJURE_REQUIRE_NOT_NULL(context.asset_database());
        (void) editor_test::write_tiny_png(editor.project_directory() / "assets" / "Ivy.png");
        (void) editor.ok("asset.import", core::json::object({{"source", "Ivy.png"}}));
        const auto id = database.find_by_path("assets://Ivy.png");
        REQUIRE(id.has_value());
        std::string expected = id->to_string();
        SUBCASE("the source supplied only the identifier") {
        }
        SUBCASE("Assets saw the picture at the start of the drag") {
            context.set_asset_drag(*id, false);
            expected = "assets://Ivy.png";
        }
        CONJURE_REQUIRE_OK(database.delete_assets(std::array{*id}));
        REQUIRE_FALSE(database.find(*id).has_value());
        hierarchy_panel panel = {};
        imgui_frame_scope scope(math::vec2(1100.0f, 650.0f));
        editor_test::ui_kit uiKit;
        const testing::log_capture logs;
        editor_ui_test::drop_asset(editor, panel, scope, id->to_string(), math::vec2(150.0f, 420.0f));
        CHECK(logs.contains(core::log_level::WARN, std::format("'{}' is no longer listed", expected)));
        CHECK(editor.scene().roots().empty());
    }

    TEST_CASE("asset_browser_panel - a picture removed before delivery is named and not mistaken for a new type") {
        editor_test::headless_editor editor(editor_test::one_worker_options());
        auto &context = editor.context();
        auto &database = CONJURE_REQUIRE_NOT_NULL(context.asset_database());
        editor_test::put_off_pictures(editor, 1);
        const auto id = database.find_by_path("assets://picture_0.png");
        REQUIRE(id.has_value());
        hierarchy_panel panel = {};
        imgui_frame_scope scope(math::vec2(1100.0f, 650.0f));
        editor_test::ui_kit uiKit;
        editor_ui_test::drop_asset(editor, panel, scope, id->to_string(), math::vec2(150.0f, 420.0f));
        auto &imports = context.imports();
        REQUIRE(imports.has_waiting_action());
        imports.tick(true);
        REQUIRE_FALSE(imports.needs_imports(*id));
        CONJURE_REQUIRE_OK(database.delete_assets(std::array{*id}));
        REQUIRE_FALSE(database.find(*id).has_value());
        imports.tick(false);
        const auto message = imports.take_refusal();
        CHECK(message.find("picture_0.png") != std::string::npos);
        CHECK(message.find("no longer in the project") != std::string::npos);
        CHECK(editor.scene().roots().empty());
    }

    TEST_CASE("asset_browser_panel - a second picture cannot replace a waiting drop or revive it on cancel") {
        editor_test::headless_editor editor(editor_test::one_worker_options());
        auto &context = editor.context();
        auto &imports = context.imports();
        auto &database = CONJURE_REQUIRE_NOT_NULL(context.asset_database());
        editor_test::put_off_pictures(editor, 2);
        const auto first = database.find_by_path("assets://picture_0.png");
        const auto next = database.find_by_path("assets://picture_1.png");
        REQUIRE(first.has_value());
        REQUIRE(next.has_value());
        hierarchy_panel panel = {};
        imgui_frame_scope scope(math::vec2(1100.0f, 650.0f));
        editor_test::ui_kit uiKit;
        const auto point = math::vec2(150.0f, 420.0f);
        editor_ui_test::drop_asset(editor, panel, scope, first->to_string(), point);
        REQUIRE(imports.has_waiting_action());
        editor_ui_test::drop_asset(editor, panel, scope, next->to_string(), point);
        const auto refusal = imports.take_refusal();
        CHECK(refusal.find("Place the picture again") != std::string::npos);
        CHECK(refusal.find("picture_1.png") != std::string::npos);
        CHECK(editor.scene().roots().empty());
        SUBCASE("keep the first drop") {
            imports.tick(false);
            REQUIRE(context.selection().size() == 1);
            const auto selected = context.selection().primary();
            const auto info = editor.ok("entity.get", core::json::object({{"entity", selected.to_string()}}));
            CHECK(info.root()["components"]["conjure.renderer.sprite"]["texture"].as_string() == first->to_string());
            CHECK(editor.scene().roots().size() == 1);
            CHECK(context.undo().size() == 1);
        }
        SUBCASE("cancel the first drop") {
            imports.cancel_wait();
            REQUIRE(editor_test::pump_until(editor, [&] { return !imports.running(); }));
            CHECK(editor.scene().roots().empty());
            CHECK(context.undo().size() == 0);
        }
        CHECK_FALSE(imports.has_waiting_action());
    }

    TEST_CASE("asset_browser_panel - a failed picture reimport cannot place its old pixels") {
        editor_test::headless_editor editor(editor_test::one_worker_options());
        auto &context = editor.context();
        auto &imports = context.imports();
        auto &database = CONJURE_REQUIRE_NOT_NULL(context.asset_database());
        const auto path = editor_test::write_tiny_png(editor.project_directory() / "assets" / "Broken.png");
        const auto imported = editor.ok("asset.import", core::json::object({{"source", "Broken.png"}}));
        const auto id = core::uuid::parse(imported.root()["uuid"].as_string());
        REQUIRE(id.has_value());
        REQUIRE(database.status_of(*id) == assets::asset_record_status::OK);
        const auto steps = context.undo().size();
        editor_test::write_file_with_folders(path, "not a picture");
        editor_test::put_off_pictures(editor, 0);
        REQUIRE(imports.needs_imports(*id));
        hierarchy_panel panel = {};
        imgui_frame_scope scope(math::vec2(1100.0f, 650.0f));
        editor_test::ui_kit uiKit;
        editor_ui_test::drop_asset(editor, panel, scope, id->to_string(), math::vec2(150.0f, 420.0f));
        REQUIRE(imports.has_waiting_action());
        // The broken file is this case's own, and the import says so once.
        testing::log_capture logs;
        logs.allow_errors();
        editor.log().allow_errors();
        imports.tick(false);
        REQUIRE_FALSE(imports.has_waiting_action());
        CHECK(database.status_of(*id) == assets::asset_record_status::IMPORT_FAILED);
        CHECK(logs.count(core::log_level::ERR) == 1);
        CHECK(logs.contains(core::log_level::ERR, "import of assets://Broken.png failed"));
        CHECK(logs.contains(core::log_level::WARN, "entity.create failed"));
        CHECK(logs.contains(core::log_level::WARN, "'Broken.png' could not be imported"));
        CHECK(context.selection().empty());
        CHECK(editor.scene().roots().empty());
        CHECK(context.undo().size() == steps);
    }

    TEST_CASE("asset_browser_panel - deferred picture delivery cannot cross scenes or enter Play") {
        editor_test::headless_editor editor(editor_test::one_worker_options());
        editor_test::loopback_session session(editor);
        editor_test::put_off_pictures(editor, 1);
        auto &context = editor.context();
        auto &imports = context.imports();
        const auto id = CONJURE_REQUIRE_NOT_NULL(context.asset_database()).find_by_path("assets://picture_0.png");
        REQUIRE(id.has_value());
        hierarchy_panel panel = {};
        imgui_frame_scope scope(math::vec2(1100.0f, 650.0f));
        editor_test::ui_kit uiKit;
        editor_ui_test::drop_asset(editor, panel, scope, id->to_string(), math::vec2(150.0f, 420.0f));
        REQUIRE(imports.has_waiting_action());
        SUBCASE("a different scene") {
            const auto other = core::json::object({{"name", "other"}, {"path", "scenes/other.scene.json"}});
            REQUIRE(session.request("scene.new", other).ok);
        }
        SUBCASE("Play starts") {
            REQUIRE(session.request("play.start").ok);
        }
        REQUIRE(editor_test::pump_until(editor, [&] { return !imports.has_waiting_action(); }));
        const auto refusal = imports.take_refusal();
        CHECK(refusal.starts_with("The picture was not placed"));
        CHECK(refusal.find("picture_0.png") != std::string::npos);
        CHECK(imports.take_refusal().empty());
        CHECK(editor.scene().roots().empty());
        CHECK(context.undo().size() == 0);
        if (!context.play().is_editing()) {
            (void) editor.ok("play.stop");
        }
    }

    TEST_CASE("asset_browser_panel - asset placement waits for the model and its independently edited prefab") {
        editor_test::headless_editor editor(editor_test::one_worker_options());
        (void) editor.ok("view.set_mode", core::json::object({{"mode", "2d"}}));
        const auto model = editor_ui_test::register_elm(editor);
        const auto created = editor.ok("prefab.create", core::json::object({{"asset", model}}));
        const auto prefab = core::uuid::parse(created.root()["uuid"].as_string());
        const auto source = core::uuid::parse(model);
        REQUIRE(prefab.has_value());
        REQUIRE(source.has_value());
        auto &context = editor.context();
        auto &files = context.filesystem();
        auto &imports = context.imports();
        // Neither file depends on the other. The model has no mesh and its prefab names no sub-assets.
        bool dragModel = true;
        SUBCASE("a model and its prefab both need an import") {
        }
        SUBCASE("the prefab itself is dragged") {
            dragModel = false;
        }
        constexpr std::string_view PATH = "assets://elm.prefab.json";
        const auto original = files.read_text_file(PATH);
        CONJURE_REQUIRE_OK(original);
        auto edited = original.value();
        const auto branch = edited.find("Branch");
        REQUIRE(branch != std::string::npos);
        edited.replace(branch, 6, "Hand painted branch");
        CONJURE_REQUIRE_OK(files.write_text_file(PATH, edited));
        if (dragModel) {
            const auto file = editor.project_directory() / "assets" / "elm.gltf";
            std::ofstream(file, std::ios::binary | std::ios::app) << "\n\n";
        }
        editor_test::put_off_pictures(editor, 0);
        REQUIRE(imports.needs_imports(*source) == dragModel);
        REQUIRE(imports.needs_imports(*prefab));
        const usize steps = context.undo().size();
        math::vec3 expected = {};
        {
            viewport_panel panel = {};
            imgui_frame_scope scope(math::vec2(1100.0f, 650.0f));
            editor_test::ui_kit uiKit;
            const math::vec2 point(490.0f, 380.0f);
            const auto dragged = dragModel ? model : prefab->to_string();
            editor_ui_test::drop_asset(editor, panel, scope, dragged, point);
            const auto &camera = context.camera();
            const auto centre = panel.rect_min() + panel.rect_size() * 0.5f;
            const auto offset = (point - centre) * camera.world_units_per_pixel(panel.rect_size().y);
            expected = math::vec3(camera.target().x + offset.x, camera.target().y - offset.y, 4.0f);
        }
        REQUIRE(imports.has_waiting_action());
        CHECK(context.undo().size() == steps);
        CHECK(editor.scene().roots().empty());
        // The drop outlives the panel and keeps its release point even if the person moves the camera.
        context.camera().set_look_at(math::vec3(25.0f, 30.0f, 10.0f), math::vec3(25.0f, 30.0f, 0.0f));
        if (dragModel) {
            editor.pump(1);
            REQUIRE(imports.has_waiting_action());
            CHECK(editor.scene().roots().empty());
            CHECK(context.undo().size() == steps);
        }
        REQUIRE(editor_test::pump_until(editor, [&] { return !imports.has_waiting_action(); }));
        CHECK_FALSE(imports.needs_imports(*source));
        CHECK_FALSE(imports.needs_imports(*prefab));
        REQUIRE(editor.scene().roots().size() == 1);
        CHECK(context.undo().size() == steps + 1);
        const auto placed = editor.scene().roots().front().entity;
        CHECK(context.selection().contains(placed));
        const auto *instance = editor.scene().world().get<scene::prefab_instance>(placed);
        CHECK(CONJURE_REQUIRE_NOT_NULL(instance).prefab.id() == *prefab);
        const auto local = editor.scene().local_transform_of(placed);
        REQUIRE(local.has_value());
        CHECK(testing::approx_equal(local->position, expected, 1.0e-4f));
        const auto children = editor.scene().tree().children_of(placed);
        REQUIRE(children.size() == 1);
        CHECK(editor.scene().name_of(children.front()).view() == "Hand painted branch");
        (void) editor.ok("history.undo");
        CHECK(editor.scene().roots().empty());
        const auto kept = files.read_text_file(PATH);
        CONJURE_REQUIRE_OK(kept);
        CHECK(kept.value() == edited);
    }

    TEST_CASE("asset_browser_panel - asset placement leaves a deferred model out of a new scene or Play") {
        editor_test::headless_editor editor(editor_test::one_worker_options());
        const auto model = editor_ui_test::register_elm(editor);
        editor_test::loopback_session session(editor);
        std::ofstream(editor.project_directory() / "assets" / "elm.gltf", std::ios::binary | std::ios::app) << "\n\n";
        editor_test::put_off_pictures(editor, 0);
        auto &context = editor.context();
        auto &imports = context.imports();
        REQUIRE(imports.progress().remaining == 1);
        hierarchy_panel panel = {};
        imgui_frame_scope scope(math::vec2(1100.0f, 650.0f));
        editor_test::ui_kit uiKit;
        editor_ui_test::drop_asset(editor, panel, scope, model, math::vec2(150.0f, 420.0f));
        REQUIRE(imports.has_waiting_action());
        REQUIRE_FALSE(context.filesystem().exists("assets://elm.prefab.json"));
        // The waiting client's change is applied before the deferred action can run.
        SUBCASE("a client opens another scene") {
            const auto other = core::json::object({{"name", "other"}, {"path", "scenes/other.scene.json"}});
            REQUIRE(session.request("scene.new", other).ok);
        }
        SUBCASE("a client starts Play") {
            REQUIRE(session.request("play.start").ok);
        }
        REQUIRE(editor_test::pump_until(editor, [&] { return !imports.has_waiting_action(); }));
        CHECK_FALSE(imports.take_refusal().empty());
        CHECK(imports.take_refusal().empty());
        CHECK(editor.scene().roots().empty());
        CHECK(context.undo().size() == 0);
        CHECK_FALSE(context.filesystem().exists("assets://elm.prefab.json"));
        CHECK_FALSE(context.filesystem().exists("assets://elm.prefab.json.meta"));
        if (!context.play().is_editing()) {
            (void) editor.ok("play.stop");
        }
    }

    TEST_CASE("asset_browser_panel - asset placement and Create prefab wait for the first cook of a model") {
        editor_test::headless_editor editor(editor_test::one_worker_options());
        auto &context = editor.context();
        auto &files = context.filesystem();
        constexpr std::string_view MODEL = R"({"asset":{"version":"2.0"},"nodes":[{"name":"Sapling"}]})";
        CONJURE_REQUIRE_OK(files.write_text_file("assets://elm.gltf", MODEL));
        editor_test::put_off_pictures(editor, 0);
        REQUIRE(context.imports().progress().remaining == 1);
        const usize steps = context.undo().size();
        usize roots = 0;
        SUBCASE("Create prefab from the menu") {
            asset_browser_panel panel = {};
            imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
            editor_test::ui_kit uiKit;
            frames(scope, panel, editor, 3);
            const auto row = row_of(editor, panel, scope, "elm.gltf");
            click_asset_menu(editor, panel, scope, row, "create_prefab");
        }
        SUBCASE("drop a model without a prefab") {
            const auto model = CONJURE_REQUIRE_NOT_NULL(context.asset_database()).find_by_path("assets://elm.gltf");
            REQUIRE(model.has_value());
            hierarchy_panel panel = {};
            imgui_frame_scope scope(math::vec2(1100.0f, 650.0f));
            editor_test::ui_kit uiKit;
            editor_ui_test::drop_asset(editor, panel, scope, model->to_string(), math::vec2(150.0f, 420.0f));
            roots = 1;
        }
        REQUIRE(context.imports().has_waiting_action());
        CHECK_FALSE(files.exists("assets://elm.prefab.json"));
        CHECK(editor.scene().roots().empty());
        CHECK(context.undo().size() == steps);
        REQUIRE(editor_test::pump_until(editor, [&] { return !context.imports().has_waiting_action(); }));
        const auto prefab = files.read_text_file("assets://elm.prefab.json");
        CONJURE_REQUIRE_OK(prefab);
        CHECK(prefab.value().find("Sapling") != std::string::npos);
        CHECK(editor.scene().roots().size() == roots);
        CHECK(context.undo().size() == steps + 1);
        (void) editor.ok("history.undo");
        CHECK(editor.scene().roots().empty());
        CHECK_FALSE(files.exists("assets://elm.prefab.json"));
        CHECK(files.exists("assets://elm.gltf"));
    }

    TEST_CASE("asset_browser_panel - Create prefab skips an edited sibling and an orphan sidecar") {
        editor_test::headless_editor editor = {};
        const auto model = editor_ui_test::register_elm(editor);
        (void) editor.ok("prefab.create", core::json::object({{"asset", model}}));
        auto &context = editor.context();
        auto &files = context.filesystem();
        constexpr std::string_view FIRST = "assets://elm.prefab.json";
        constexpr std::string_view ORPHAN = "assets://elm 2.prefab.json.meta";
        constexpr std::string_view NEXT = "assets://elm 3.prefab.json";
        const auto original = files.read_text_file(FIRST);
        CONJURE_REQUIRE_OK(original);
        auto edited = core::json::document::parse(*original);
        CONJURE_REQUIRE_OK(edited);
        edited->set("name", "My Elm");
        const std::string text = edited->to_string();
        CONJURE_REQUIRE_OK(files.write_text_file(FIRST, text));
        CONJURE_REQUIRE_OK(files.write_text_file(ORPHAN, "keep this"));
        const usize before = context.undo().size();
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        frames(scope, panel, editor, 3);
        const auto row = row_of(editor, panel, scope, "elm.gltf");
        click_asset_menu(editor, panel, scope, row, "create_prefab");
        CHECK(context.undo().size() == before + 1);
        REQUIRE(files.exists(NEXT));
        CHECK_FALSE(files.exists("assets://elm 2.prefab.json"));
        (void) editor.ok("history.undo");
        CHECK_FALSE(files.exists(NEXT));
        (void) editor.ok("history.redo");
        CHECK(files.exists(NEXT));
        const auto kept = files.read_text_file(FIRST);
        CONJURE_REQUIRE_OK(kept);
        CHECK(*kept == text);
        const auto sidecar = files.read_text_file(ORPHAN);
        CONJURE_REQUIRE_OK(sidecar);
        CHECK(*sidecar == "keep this");
    }

    TEST_CASE("asset_browser_panel - asset placement offers Create prefab on a model in List and Tiles") {
        editor_test::headless_editor editor = {};
        const std::string model = editor_ui_test::register_elm(editor);
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        math::vec2 point = {};
        SUBCASE("the list row") {
            frames(scope, panel, editor, 3);
            point = row_point(row_of(editor, panel, scope, "elm.gltf"));
        }
        SUBCASE("the tile carries the same uuid") {
            editor.context().user_settings().assetsView = assets_view::TILES;
            frames(scope, panel, editor, 3);
            bool found = false;
            for (const auto &tile : items_of(kit::widget_kind::GRID_TILE)) {
                if (record().text_of(tile) == "elm") {
                    point = tile.bounds.centre();
                    found = true;
                    break;
                }
            }
            REQUIRE(found);
            scope.set_mouse(point, false);
            draw_frame(scope, panel, editor);
            scope.set_mouse(point, true);
            draw_frame(scope, panel, editor);
            scope.set_mouse(point + math::vec2(40.0f, 0.0f), true);
            frames(scope, panel, editor, 2);
            CHECK(kit::dragged_tile() == model);
            scope.set_mouse(point, false);
            frames(scope, panel, editor, 3);
            CHECK_FALSE(kit::dragged_tile().has_value());
        }
        const usize before = editor.context().undo().size();
        right_click_at(editor, panel, scope, point);
        REQUIRE(menu_labels() == std::vector<std::string>{
          "Properties", "Rename F2", "Cut Ctrl+X", "Duplicate Ctrl+D", "Reimport", "Create prefab",
          REVEAL_LABEL, "Copy Path", "Copy Relative Path", "Copy UUID", "Delete Del",
        });
        ImGui::ActivateItemByID(CONJURE_REQUIRE_NOT_NULL(record().find("create_prefab")).id);
        frames(scope, panel, editor, 2);
        CHECK(editor.scene().roots().empty());
        CHECK(editor.context().undo().size() == before + 1);
        CHECK(editor.context().filesystem().exists("assets://elm.prefab.json"));
        (void) editor.ok("history.undo");
        CHECK_FALSE(editor.context().filesystem().exists("assets://elm.prefab.json"));
        CHECK(editor.context().filesystem().exists("assets://elm.gltf"));
    }

    TEST_CASE("asset_browser_panel - a multi-picture drag names the single picture placed under the pointer") {
        editor_test::headless_editor editor = {};
        auto &context = editor.context();
        context.user_settings().assetsView = assets_view::LIST;
        for (const auto name : {"one.png", "two.png"}) {
            (void) editor_test::write_tiny_png(editor.project_directory() / "assets" / name);
            (void) editor.ok("asset.import", core::json::object({{"source", name}}));
        }
        asset_browser_panel assetsPanel = {};
        viewport_panel scenePanel = {};
        imgui_frame_scope scope(math::vec2(1800.0f, 720.0f));
        editor_test::ui_kit uiKit;
        const auto frame = [&](math::vec2 at, bool held) {
            scope.set_mouse(at, held);
            assetsPanel.update(context);
            scenePanel.update(context);
            scope.begin_frame();
            {
                const editor_test::kit_frame kitFrame(context);
                ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f), ImGuiCond_Always);
                ImGui::SetNextWindowSize(ImVec2(900.0f, 500.0f), ImGuiCond_Always);
                assetsPanel.draw(context);
                ImGui::SetNextWindowPos(ImVec2(920.0f, 0.0f), ImGuiCond_Always);
                ImGui::SetNextWindowSize(ImVec2(800.0f, 600.0f), ImGuiCond_Always);
                scenePanel.draw(context);
            }
            scope.end_frame();
        };
        const math::vec2 away(400.0f, 640.0f);
        frame(away, false);
        frame(away, false);
        REQUIRE(editor_test::step_until([&] { frame(away, false); }, [&] { return lists_disk_folders(editor); }));
        const auto first = listed_row("one.png");
        const auto second = listed_row("two.png");
        REQUIRE(first.has_value());
        REQUIRE(second.has_value());
        const auto one = row_point(*first);
        const auto two = row_point(*second);
        auto &io = ImGui::GetIO();
        const auto control = io.ConfigMacOSXBehaviors ? ImGuiMod_Super : ImGuiMod_Ctrl;
        bool multiple = false;
        SUBCASE("only one picture selected") {
        }
        SUBCASE("two selected pictures") {
            multiple = true;
            frame(one, false);
            frame(one, true);
            frame(one, false);
            io.AddKeyEvent(control, true);
        }
        frame(two, false);
        frame(two, true);
        frame(two, false);
        io.AddKeyEvent(control, false);
        frame(two, false);
        frame(two, false);
        const auto target = scenePanel.rect_min() + scenePanel.rect_size() * 0.5f;
        // The line is Info, which the person's Console shows and the test editor leaves out.
        const editor_test::info_log_scope information = {};
        const testing::log_capture logs;
        frame(two, true);
        frame(two + math::vec2(30.0f, 0.0f), true);
        frame(target, true);
        frame(target, true);
        REQUIRE(kit::dragged_tile() == uuid_of(editor, "two.png"));
        const auto dragged = core::uuid::parse(*kit::dragged_tile());
        REQUIRE(dragged.has_value());
        CHECK(context.dragged_asset_path(*dragged) == "assets://two.png");
        frame(target, false);
        frame(target, false);
        REQUIRE(editor.scene().roots().size() == 1);
        CHECK(editor.scene().name_of(editor.scene().roots().front().entity).view() == "two");
        CHECK(std::ranges::count_if(logs.messages(), [](const auto &line) {
            return line.find("Only 'two.png'") != std::string::npos;
        }) == (multiple ? 1 : 0));
    }

    TEST_CASE("asset_browser_panel - asset placement from List or Tiles into Scene creates and places once") {
        editor_test::headless_editor editor = {};
        const auto model = editor_ui_test::register_elm(editor);
        auto &context = editor.context();
        const usize steps = context.undo().size();
        bool tiles = false;
        bool popup = false;
        bool outside = false;
        bool loseFocus = false;
        SUBCASE("a List row") {
            context.user_settings().assetsView = assets_view::LIST;
        }
        SUBCASE("a tile") {
            context.user_settings().assetsView = assets_view::TILES;
            tiles = true;
        }
        SUBCASE("a popup takes the release") {
            popup = true;
        }
        SUBCASE("outside all targets") {
            outside = true;
        }
        SUBCASE("focus is lost before release") {
            loseFocus = true;
        }
        asset_browser_panel assetsPanel = {};
        viewport_panel scenePanel = {};
        imgui_frame_scope scope(math::vec2(1800.0f, 720.0f));
        editor_test::ui_kit uiKit;
        const auto frame = [&](const math::vec2 &at, bool held, bool openPopup = false) {
            scope.set_mouse(at, held);
            assetsPanel.update(context);
            scenePanel.update(context);
            scope.begin_frame();
            {
                const editor_test::kit_frame kitFrame(context);
                ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f), ImGuiCond_Always);
                ImGui::SetNextWindowSize(ImVec2(900.0f, 500.0f), ImGuiCond_Always);
                assetsPanel.draw(context);
                if (openPopup) {
                    ImGui::OpenPopup("In front");
                }
                if (ImGui::BeginPopup("In front")) {
                    ImGui::TextUnformatted("Open menu");
                    ImGui::EndPopup();
                }
                ImGui::SetNextWindowPos(ImVec2(920.0f, 0.0f), ImGuiCond_Always);
                ImGui::SetNextWindowSize(ImVec2(800.0f, 600.0f), ImGuiCond_Always);
                scenePanel.draw(context);
            }
            scope.end_frame();
        };
        const math::vec2 away(400.0f, 640.0f);
        frame(away, false);
        frame(away, false);
        REQUIRE(editor_test::step_until([&] { frame(away, false); }, [&] { return lists_disk_folders(editor); }));
        math::vec2 point = {};
        if (tiles) {
            for (const auto &tile : items_of(kit::widget_kind::GRID_TILE)) {
                if (record().text_of(tile) == "elm") {
                    point = tile.bounds.centre();
                    break;
                }
            }
            REQUIRE(point.x > 0.0f);
        } else {
            const auto row = listed_row("elm.gltf");
            REQUIRE(row.has_value());
            point = row_point(*row);
        }
        const auto target = scenePanel.rect_min() + scenePanel.rect_size() * 0.5f;
        frame(point, false);
        frame(point, true);
        frame(point + math::vec2(30.0f, 0.0f), true);
        frame(target, true);
        frame(target, true, popup);
        REQUIRE(kit::dragged_tile() == model);
        REQUIRE(editor.scene().roots().empty());
        REQUIRE_FALSE(context.filesystem().exists("assets://elm.prefab.json"));
        if (loseFocus) {
            ImGui::GetIO().AddFocusEvent(false);
        }
        frame(outside ? away : target, false);
        frame(target, false);
        frame(target, false);
        if (outside || popup || loseFocus) {
            CHECK_FALSE(context.filesystem().exists("assets://elm.prefab.json"));
            CHECK(editor.scene().roots().empty());
            CHECK(context.undo().size() == steps);
            return;
        }
        REQUIRE(editor.scene().roots().size() == 1);
        CHECK(context.selection().contains(editor.scene().roots().front().entity));
        REQUIRE(context.filesystem().exists("assets://elm.prefab.json"));
        CHECK(context.undo().size() == steps + 1);
        (void) editor.ok("history.undo");
        CHECK(editor.scene().roots().empty());
        CHECK_FALSE(context.filesystem().exists("assets://elm.prefab.json"));
        (void) editor.ok("history.redo");
        CHECK(editor.scene().roots().size() == 1);
        CHECK(context.filesystem().exists("assets://elm.prefab.json"));
    }

    TEST_CASE("asset_browser_panel - asset placement uses a stamped prefab even after its content changes") {
        editor_test::headless_editor editor = {};
        const auto model = editor_ui_test::register_elm(editor);
        const auto custom = editor.ok("prefab.create", core::json::object({{"asset", model}, {"path", "custom"}}));
        std::string chosen(custom.root()["uuid"].as_string());
        std::string path = "assets://custom.prefab.json";
        SUBCASE("one custom prefab") {
            CHECK_FALSE(editor.context().filesystem().exists("assets://elm.prefab.json"));
        }
        SUBCASE("the sibling takes priority") {
            const auto sibling = editor.ok("prefab.create", core::json::object({{"asset", model}}));
            chosen = std::string(sibling.root()["uuid"].as_string());
            path = "assets://elm.prefab.json";
        }
        auto &files = editor.context().filesystem();
        const auto source = files.read_text_file(path);
        CONJURE_REQUIRE_OK(source);
        std::string edited = source.value();
        const auto index = edited.find("Branch");
        REQUIRE(index != std::string::npos);
        edited.replace(index, 6, "Twig");
        CONJURE_REQUIRE_OK(files.write_text_file(path, edited));
        (void) editor.ok("asset.reimport", core::json::object({{"asset", chosen}}));
        const usize before = editor.context().undo().size();
        hierarchy_panel panel = {};
        imgui_frame_scope scope(math::vec2(1100.0f, 650.0f));
        editor_test::ui_kit uiKit;
        editor_ui_test::drop_asset(editor, panel, scope, model, math::vec2(150.0f, 420.0f));
        REQUIRE(editor.context().undo().size() == before + 1);
        const auto root = editor.scene().find_guid(editor.context().selection().primary());
        REQUIRE_FALSE(root.is_null());
        const auto *instance = editor.scene().world().get<scene::prefab_instance>(root);
        CHECK(CONJURE_REQUIRE_NOT_NULL(instance).prefab.id().to_string() == chosen);
        const auto children = editor.scene().tree().children_of(root);
        REQUIRE(children.size() == 1);
        CHECK(editor.scene().name_of(children.front()).view() == "Twig");
        (void) editor.ok("history.undo");
        CHECK(editor.scene().roots().empty());
        const auto kept = files.read_text_file(path);
        CONJURE_REQUIRE_OK(kept);
        CHECK(kept.value() == edited);
        CHECK(files.exists("assets://elm.prefab.json") == (path == "assets://elm.prefab.json"));
    }

    TEST_CASE("asset_browser_panel - asset placement refuses a foreign sibling or ambiguous model prefabs") {
        editor_test::headless_editor editor = {};
        const auto model = editor_ui_test::register_elm(editor);
        auto &files = editor.context().filesystem();
        constexpr std::string_view SIBLING = "assets://elm.prefab.json";
        std::string_view reason = {};
        SUBCASE("a file outside the database already has that name") {
            CONJURE_REQUIRE_OK(files.write_text_file(SIBLING, "leave alone"));
            reason = "elm.prefab.json";
        }
        SUBCASE("two matching custom paths") {
            (void) editor.ok("prefab.create", core::json::object({{"asset", model}, {"path", "winter"}}));
            (void) editor.ok("prefab.create", core::json::object({{"asset", model}, {"path", "summer"}}));
            reason = "several prefabs";
        }
        const testing::log_capture logs;
        const usize steps = editor.context().undo().size();
        hierarchy_panel panel = {};
        imgui_frame_scope scope(math::vec2(1100.0f, 650.0f));
        editor_test::ui_kit uiKit;
        editor_ui_test::drop_asset(editor, panel, scope, model, math::vec2(150.0f, 420.0f));
        CHECK(logs.contains(core::log_level::WARN, reason));
        CHECK(editor.context().undo().size() == steps);
        CHECK(editor.scene().roots().empty());
        if (files.exists(SIBLING)) {
            const auto kept = files.read_text_file(SIBLING);
            CONJURE_REQUIRE_OK(kept);
            CHECK(kept.value() == "leave alone");
        } else {
            CHECK(reason == "several prefabs");
        }
        CHECK_FALSE(files.exists("assets://elm.prefab.json.meta"));
    }
#endif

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

    TEST_CASE("asset_browser_panel - #538 a narrow list shows at least 12 letters of a name, a wide one is as before") {
        const std::filesystem::path fonts = editor_test::bundled_font_folder();
        editor_test::headless_editor editor = {};
        constexpr std::string_view NAME = "abcdefghijklmnopqrstuvwxyz.png";
        (void) editor_test::write_tiny_png(editor.project_directory() / "assets" / NAME);
        (void) editor.ok("asset.import", core::json::object({{"source", std::string(NAME)}}));
        for (const f32 scale : {1.0f, 2.0f}) {
            CAPTURE(scale);
            asset_browser_panel panel = {};
            imgui_frame_scope scope(math::vec2(2000.0f, 1200.0f));
            editor_test::ui_kit uiKit;
            const theme &midnight = editor.context().themes().active();
            uiKit.kit().apply_theme(midnight, scale);
            const std::array<std::filesystem::path, 1> folders = {fonts};
            CONJURE_REQUIRE_OK(uiKit.kit().type().try_rebuild(midnight, scale, folders));
            uiKit.kit().set_metrics(nullptr);
            frames(scope, panel, editor, 2);
            const auto draw_at = [&](f32 width) {
                for (int frame = 0; frame < 3; ++frame) {
                    panel.update(editor.context());
                    scope.begin_frame();
                    {
                        const editor_test::kit_frame kitFrame(editor.context());
                        ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f), ImGuiCond_Always);
                        ImGui::SetNextWindowSize(ImVec2(width, 500.0f * scale), ImGuiCond_Always);
                        panel.draw(editor.context());
                    }
                    scope.end_frame();
                }
            };
            const auto columns = [] {
                std::vector<kit::rect> found = {};
                for (const kit::record_item &item : items_of(kit::widget_kind::TABLE_HEADER)) {
                    if (record().key_of(item) != "resize") {
                        found.push_back(item.bounds);
                    }
                }
                REQUIRE(found.size() == 3);
                return found;
            };
            const auto letters = [&] {
                const std::optional<usize> row = listed_row(NAME);
                REQUIRE(row.has_value());
                const kit::rect name = columns().front();
                kit::rect cell = items_of(kit::widget_kind::TABLE_ROW)[*row].bounds;
                cell.min.x = name.min.x;
                cell.max.x = name.max.x;
                return glyph_widths_in(cell, uiKit.kit().tokens().colour(kit::colour_token::BODY_TEXT)).size();
            };
            // The owner's picture of 1 January: a panel 567 px wide at 100 %, the tree open beside the list.
            draw_at(567.0f * scale);
            CHECK(columns()[0].width() >= 159.0f * scale);
            CHECK(columns()[1].width() >= 63.0f * scale);
            CHECK(columns()[1].width() < 180.0f * scale);
            CHECK(columns()[2].width() == doctest::Approx(64.0f * scale));
            const usize shown = letters();
            CHECK(shown >= 12);
            CHECK(shown < NAME.size());
            // Wide enough for everything, Type and Status have their full widths and the name is whole.
            draw_at(980.0f * scale);
            CHECK(columns()[1].width() == doctest::Approx(180.0f * scale));
            CHECK(columns()[2].width() == doctest::Approx(110.0f * scale));
            CHECK(letters() == NAME.size());
        }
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
        const usize scene = row_of(editor, panel, scope, "scenes/test.scene.json");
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
        constexpr std::string_view OTHER = "assets://scenes/other.scene.json";
        constexpr std::string_view LAST = "assets://scenes/last.scene.json";
        for (const std::string_view name : {"scenes/other", "scenes/last"}) {
            (void) editor.ok("scene.save_as", core::json::object({{"path", name}}));
        }
        panel.request_delete(editor.context(), uuid_of(editor, OTHER), OTHER);
        CHECK_FALSE(panel.has_pending_delete());
        CHECK_FALSE(editor.context().filesystem().exists(OTHER));
        CHECK(editor.context().scene_path() == LAST);
        // But not the one that the project starts in: it stays until that is answered.
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        panel.request_delete(editor.context(), uuid_of(editor, TEST_SCENE), TEST_SCENE);
        frames(scope, panel, editor, 3);
        CHECK(asked() == "Delete File");
        CHECK(says("Used by Project Settings"));
        CHECK_FALSE(label_holds("The open scene closes."));
        CHECK(std::filesystem::exists(test_scene_file(editor)));
        CHECK(editor.context().scene_path() == LAST);
    }

    TEST_CASE("asset_browser_panel - Delete takes a row whose file is gone off the list, asking while it is used") {
        editor_test::headless_editor editor = {};
        const std::filesystem::path assets = editor.project_directory() / "assets";
        for (const std::string_view name : {"used.png", "unused.png"}) {
            (void) editor_test::write_tiny_png(assets / std::filesystem::path(name));
            (void) editor.ok("asset.import", core::json::object({{"source", name}}));
        }
        const std::string used = uuid_of(editor, "used.png");
        const std::string unused = uuid_of(editor, "unused.png");
        const std::string sprite = editor.create_entity("Sprite");
        (void) editor.ok("component.add", core::json::object({
          {"entity", sprite},
          {"type", "sprite"},
          {"value", core::json::object({{"texture", used}})},
        }));
        (void) editor.ok("scene.save");
        std::error_code failure = {};
        REQUIRE(std::filesystem::remove(assets / "used.png", failure));
        REQUIRE(std::filesystem::remove(assets / "unused.png", failure));
        CONJURE_REQUIRE_OK(editor.context().asset_database()->scan());
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        frames(scope, panel, editor, 2);
        REQUIRE(listed_row("unused.png").has_value());

        // Nothing uses it: it goes at once, and undo lists it again.
        panel.request_delete(editor.context(), unused, "assets://unused.png");
        CHECK_FALSE(panel.has_pending_missing_delete());
        frames(scope, panel, editor, 2);
        CHECK_FALSE(listed_row("unused.png").has_value());
        (void) editor.ok("history.undo");
        frames(scope, panel, editor, 2);
        CHECK(listed_row("unused.png").has_value());

        // The scene uses the other one: the question names it, and Cancel keeps the row.
        panel.request_delete(editor.context(), used, "assets://used.png");
        REQUIRE(panel.has_pending_missing_delete());
        frames(scope, panel, editor, 2);
        REQUIRE(record().find(asset_browser_panel::MISSING_DIALOG_KEY) != nullptr);
        CHECK(record().text_of(*record().find(asset_browser_panel::MISSING_DIALOG_KEY)) == "Broken Reference");
        CHECK(record().text_of(CONJURE_REQUIRE_NOT_NULL(record().find("confirm"))) == "Remove References");
        CHECK(record().text_of(CONJURE_REQUIRE_NOT_NULL(record().find("alternative"))) == "Replace...");
        CHECK(record().text_of(CONJURE_REQUIRE_NOT_NULL(record().find("cancel"))) == "Cancel");
        CHECK(says("The file used.png is missing."));
        CHECK(says("Used By"));
        CHECK(says("test"));
        CHECK_FALSE(label_holds("dead link"));
        ImGui::ActivateItemByID(record().find("cancel")->id);
        frames(scope, panel, editor, 3);
        CHECK_FALSE(panel.has_pending_missing_delete());
        CHECK(listed_row("used.png").has_value());

        // Remove takes it off the list all the same.
        panel.request_delete(editor.context(), used, "assets://used.png");
        frames(scope, panel, editor, 2);
        ImGui::ActivateItemByID(record().find("confirm")->id);
        frames(scope, panel, editor, 3);
        CHECK_FALSE(panel.has_pending_missing_delete());
        CHECK_FALSE(listed_row("used.png").has_value());
        (void) editor.ok("history.undo");
        frames(scope, panel, editor, 2);
        CHECK(listed_row("used.png").has_value());

        // The file back while the question is up: it no longer applies.
        panel.request_delete(editor.context(), used, "assets://used.png");
        frames(scope, panel, editor, 2);
        REQUIRE(panel.has_pending_missing_delete());
        (void) editor_test::write_tiny_png(assets / "used.png");
        SUBCASE("a scan has seen it") {
            CONJURE_REQUIRE_OK(editor.context().asset_database()->scan());
        }
        SUBCASE("the records changed though the asset's own did not") {
            (void) editor.ok("asset.create_material", core::json::object({{"path", "other"}}));
        }
        SUBCASE("no scan has yet, and Remove is pressed") {
            const testing::log_capture logs = {};
            panel.confirm_missing_delete(editor.context());
            // Nothing is asked of the command, which would refuse.
            CHECK(logs.messages(core::log_level::WARN).empty());
        }
        frames(scope, panel, editor, 3);
        CHECK_FALSE(panel.has_pending_missing_delete());
        CHECK(listed_row("used.png").has_value());
        CHECK(std::filesystem::is_regular_file(assets / "used.png"));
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
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        panel.request_delete(editor.context(), uuid, TEST_SCENE);
        frames(scope, panel, editor, 3);
        // The question is raised exactly where the command would refuse: nothing was deleted behind the dialog.
        CHECK(asked() == "Delete File");
        CHECK(says("The open scene closes."));
        CHECK(std::filesystem::is_regular_file(test_scene_file(editor)));
        CHECK(editor.context().has_scene());
        CHECK(editor.fail("asset.delete", core::json::object({{"asset", uuid}})) == protocol_error_code::INVALID_ARGS);
    }

    TEST_CASE("regression - code sweep F656 asset_browser_panel asks before deleting the open scene") {
        used_files test;
        auto &editor = test.editor;
        (void) editor.create_entity("Kept");
        (void) editor.ok("scene.save");
        const std::string uuid = uuid_of(editor, TEST_SCENE);
        const std::filesystem::path project = editor.project_directory() / editor.context().project()->file_name();
        const auto starts_in_scene = [&] {
            return editor_test::read_text_file(project).find("scenes/test.scene.json") != std::string::npos;
        };
        REQUIRE(starts_in_scene());

        // The Delete action only raises the question, and drawing it answers nothing on its own: nothing is closed
        // and nothing is deleted.
        test.delete_file(uuid, TEST_SCENE);
        CHECK(asked() == "Delete File");
        CHECK(says("The following file is still in use:"));
        CHECK(says("test"));
        CHECK(says("Used by Project Settings"));
        CHECK(test.choices() == std::vector<std::string>{"Choose..."});
        CHECK(std::filesystem::is_regular_file(test_scene_file(editor)));
        CHECK(editor.context().has_scene());

        // Cancel keeps the scene and its file.
        test.press("cancel");
        CHECK(asked().empty());
        CHECK(std::filesystem::is_regular_file(test_scene_file(editor)));
        CHECK(editor.context().scene_path() == TEST_SCENE);
        CHECK(starts_in_scene());
        (void) editor.ok("entity.get", core::json::object({{"entity", "Kept"}}));

        // Delete deletes the file and closes the scene; undo brings the file back, and the project starts in it again.
        (void) editor.create_entity("Unsaved");
        test.delete_file(uuid, TEST_SCENE);
        test.press("resolution");
        test.press("clear_file");
        CHECK(std::filesystem::is_regular_file(test_scene_file(editor)));
        test.press("confirm");
        CHECK(asked().empty());
        CHECK_FALSE(std::filesystem::exists(test_scene_file(editor)));
        CHECK_FALSE(editor.context().has_scene());
        CHECK_FALSE(starts_in_scene());
        (void) editor.ok("history.undo");
        CHECK(std::filesystem::is_regular_file(test_scene_file(editor)));
        CHECK(uuid_of(editor, TEST_SCENE) == uuid);
        CHECK(starts_in_scene());
    }

    TEST_CASE("asset_browser_panel - the question about the open scene says what is lost and its buttons answer it") {
        editor_test::headless_editor editor = {};
        (void) editor.create_entity("Kept");
        (void) editor.ok("scene.save");
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        frames(scope, panel, editor, 2);
        // The row's Delete raises it.
        (void) editor.create_entity("Unsaved");
        const usize scene = row_of(editor, panel, scope, "scenes/test.scene.json");
        click_asset_menu(editor, panel, scope, scene, asset_browser_panel::DELETE_ITEM);
        frames(scope, panel, editor, 3);
        const auto press = [&](std::string_view key) {
            ImGui::ActivateItemByID(CONJURE_REQUIRE_NOT_NULL(record().find(key)).id);
            frames(scope, panel, editor, 3);
        };
        const auto disabled = [] {
            return CONJURE_REQUIRE_NOT_NULL(record().find("confirm")).has(kit::item_state_flags::DISABLED);
        };
        REQUIRE(record().find(asset_browser_panel::FOLDER_DIALOG_KEY) != nullptr);
        CHECK(asked() == "Delete File");
        CHECK(says("The open scene closes. Its unsaved changes are lost, even if you undo."));
        CHECK(button_text("confirm") == "Delete");
        CHECK(button_text("cancel") == "Cancel");
        // The project starts in this scene. Until that is answered, Delete does nothing.
        CHECK(disabled());
        press("confirm");
        CHECK(editor.context().has_scene());
        press("resolution");
        press("clear_file");
        CHECK_FALSE(disabled());

        SUBCASE("regression - phase4a panels-8 Enter deletes nothing: only a press of Delete does") {
            move_key(editor, panel, scope, ImGuiKey_Enter);
            CHECK(asked() == "Delete File");
            CHECK(editor.context().has_scene());
            CHECK(std::filesystem::is_regular_file(test_scene_file(editor)));
        }
        SUBCASE("Cancel keeps the scene") {
            press("cancel");
            CHECK(asked().empty());
            CHECK(editor.context().has_scene());
            CHECK(std::filesystem::is_regular_file(test_scene_file(editor)));
        }
        SUBCASE("Escape keeps the scene") {
            move_key(editor, panel, scope, ImGuiKey_Escape);
            CHECK(asked().empty());
            CHECK(editor.context().has_scene());
            CHECK(std::filesystem::is_regular_file(test_scene_file(editor)));
        }
        SUBCASE("Delete deletes the file and closes the scene") {
            press("confirm");
            CHECK(asked().empty());
            CHECK_FALSE(editor.context().has_scene());
            CHECK_FALSE(std::filesystem::exists(test_scene_file(editor)));
        }
        SUBCASE("while playing, Delete is disabled and the question says why") {
            (void) editor.ok("play.start");
            frames(scope, panel, editor, 2);
            const auto &why = CONJURE_REQUIRE_NOT_NULL(line_of("Stop Play before resolving references."));
            CHECK(why.text == kit::colour_token::ERR);
            CHECK(disabled());
            const testing::log_capture logs;
            press("confirm");
            CHECK(asked() == "Delete File");
            CHECK(editor.context().has_scene());
            CHECK(std::filesystem::is_regular_file(test_scene_file(editor)));
            CHECK(logs.count(core::log_level::WARN) == 0);
            (void) editor.ok("play.stop");
            frames(scope, panel, editor, 2);
            CHECK_FALSE(says("Stop Play before resolving references."));
            CHECK_FALSE(disabled());
        }
    }

    TEST_CASE("asset_browser_panel - an open scene that nothing uses gets a question of its own") {
        used_files test;
        auto &editor = test.editor;
        auto &panel = test.panel;
        (void) editor.create_entity("Kept");
        (void) editor.ok("scene.save");
        const std::string uuid = uuid_of(editor, TEST_SCENE);
        // The first scene that is saved becomes the one the project starts in.
        (void) editor.ok("project.set_settings", core::json::object({
          {"settings", core::json::object({{"startup_scene", ""}})}
        }));
        (void) editor.create_entity("Unsaved");
        test.delete_file(uuid, TEST_SCENE);
        REQUIRE(panel.has_pending_delete());
        CHECK(panel.pending_delete_path() == TEST_SCENE);
        REQUIRE(record().find(asset_browser_panel::DELETE_DIALOG_KEY) != nullptr);
        CHECK(asked() == "Delete Open Scene");
        CHECK(editor_test::title_sign(asset_browser_panel::DELETE_DIALOG_KEY) == kit::colour_token::WARNING);
        CHECK(says("Deleting test closes it. Its unsaved changes are lost, even if you undo."));
        CHECK(button_text("confirm") == "Delete");
        CHECK(button_text("cancel") == "Cancel");
        const auto file = test_scene_file(editor);

        SUBCASE("Enter deletes nothing, and Escape keeps the scene") {
            move_key(editor, panel, test.scope, ImGuiKey_Enter);
            CHECK(panel.has_pending_delete());
            CHECK(asked() == "Delete Open Scene");
            move_key(editor, panel, test.scope, ImGuiKey_Escape);
            CHECK_FALSE(panel.has_pending_delete());
            CHECK(panel.pending_delete_path().empty());
            CHECK(asked().empty());
            CHECK(editor.context().scene_path() == TEST_SCENE);
            CHECK(std::filesystem::is_regular_file(file));
        }
        SUBCASE("Cancel keeps the scene") {
            test.press("cancel");
            CHECK_FALSE(panel.has_pending_delete());
            CHECK(asked().empty());
            CHECK(editor.context().scene_path() == TEST_SCENE);
            CHECK(std::filesystem::is_regular_file(file));
            (void) editor.ok("entity.get", core::json::object({{"entity", "Unsaved"}}));
        }
        SUBCASE("Delete closes the scene, and Undo brings back the file") {
            test.press("confirm");
            CHECK_FALSE(panel.has_pending_delete());
            CHECK(asked().empty());
            CHECK_FALSE(editor.context().has_scene());
            CHECK_FALSE(std::filesystem::exists(file));
            (void) editor.ok("history.undo");
            CHECK(std::filesystem::is_regular_file(file));
            CHECK(uuid_of(editor, TEST_SCENE) == uuid);
        }
        SUBCASE("while playing, Delete is disabled and the question says why") {
            (void) editor.ok("play.start");
            frames(test.scope, panel, editor, 2);
            const auto &why = CONJURE_REQUIRE_NOT_NULL(line_of("Stop playing before deleting the open scene."));
            CHECK(why.text == kit::colour_token::ERR);
            CHECK(CONJURE_REQUIRE_NOT_NULL(record().find("confirm")).has(kit::item_state_flags::DISABLED));
            const testing::log_capture logs;
            test.press("confirm");
            CHECK(panel.has_pending_delete());
            CHECK(editor.context().has_scene());
            CHECK(logs.count(core::log_level::WARN) == 0);
            (void) editor.ok("play.stop");
            frames(test.scope, panel, editor, 2);
            CHECK_FALSE(says("Stop playing before deleting the open scene."));
            CHECK_FALSE(CONJURE_REQUIRE_NOT_NULL(record().find("confirm")).has(kit::item_state_flags::DISABLED));
        }
        SUBCASE("a file that goes away meanwhile changes the question instead of the scene") {
            REQUIRE(std::filesystem::remove(file));
            test.press("confirm");
            CHECK(panel.has_pending_delete());
            CHECK(editor.context().has_scene());
            CHECK(asked() == "Remove Open Scene");
            CHECK(editor_test::title_sign(asset_browser_panel::DELETE_DIALOG_KEY) == kit::colour_token::WARNING);
            CHECK(says(ONLY_COPY));
            CHECK(says("After Remove, Undo can't bring the scene back."));
            test.press("confirm");
            CHECK_FALSE(panel.has_pending_delete());
            CHECK_FALSE(editor.context().has_scene());
        }
        SUBCASE("a scene that closes meanwhile takes the question with it, whatever was pressed") {
            ImGui::ActivateItemByID(CONJURE_REQUIRE_NOT_NULL(record().find("confirm")).id);
            (void) editor.ok("scene.close", core::json::object({{"discard", true}}));
            frames(test.scope, panel, editor, 3);
            CHECK_FALSE(panel.has_pending_delete());
            CHECK(asked().empty());
            CHECK(std::filesystem::is_regular_file(file));
        }
    }

    TEST_CASE("asset_browser_panel - Delete on a saved open scene says that it closes, and warns of nothing") {
        used_files test;
        auto &editor = test.editor;
        (void) editor.create_entity("Kept");
        (void) editor.ok("scene.save");
        // The first scene that is saved becomes the one the project starts in.
        (void) editor.ok("project.set_settings", core::json::object({
          {"settings", core::json::object({{"startup_scene", ""}})}
        }));
        test.delete_file(uuid_of(editor, TEST_SCENE), TEST_SCENE);
        CHECK(asked() == "Delete Open Scene");
        CHECK(editor_test::title_sign(asset_browser_panel::DELETE_DIALOG_KEY) == kit::colour_token::CLEAR);
        CHECK(says("Deleting test closes it."));
        CHECK(editor.context().has_scene());
    }

    TEST_CASE("regression - code sweep F656 asset_browser_panel keeps the question up while playing instead of "
      "sending a delete the command refuses") {
        used_files test;
        auto &editor = test.editor;
        auto &panel = test.panel;
        auto &scope = test.scope;
        (void) editor.create_entity("Kept");
        (void) editor.ok("scene.save");
        const std::string uuid = uuid_of(editor, TEST_SCENE);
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
        // Now the command answers: the project starts in this scene, and that needs an answer first.
        frames(scope, panel, editor, 4);
        CHECK(asked() == "Delete File");
        CHECK(says("The open scene closes."));
        CHECK(std::filesystem::is_regular_file(test_scene_file(editor)));
        CHECK(editor.context().has_scene());
        for (const std::string_view key : {"resolution", "clear_file", "confirm"}) {
            test.press(key);
        }
        CHECK(asked().empty());
        CHECK_FALSE(std::filesystem::exists(test_scene_file(editor)));
        CHECK_FALSE(editor.context().has_scene());
    }

    TEST_CASE("asset_browser_panel - all ten users are reachable in the missing asset question") {
        editor_test::headless_editor editor = {};
        const std::filesystem::path file = editor.project_directory() / "assets" / "used.png";
        (void) editor_test::write_tiny_png(file);
        (void) editor.ok("asset.import", core::json::object({{"source", "used.png"}}));
        const std::string used = uuid_of(editor, "used.png");
        (void) editor.ok("entity.create", core::json::object({
          {"name", "Sprite"},
          {"components", core::json::object({
            {"conjure.renderer.sprite", core::json::object({{"texture", used}})}
          })},
        }));
        constexpr usize SCENES = 10;
        for (usize index = 0; index < SCENES; ++index) {
            (void) editor.ok(
              "scene.save_as",
              core::json::object({{"path", std::format("scenes/user{}", index)}})
            );
        }
        std::error_code failure = {};
        REQUIRE(std::filesystem::remove(file, failure));
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        panel.request_delete(editor.context(), used, "assets://used.png");
        frames(scope, panel, editor, 2);
        REQUIRE(panel.has_pending_missing_delete());
        CHECK(says("The file used.png is missing."));
        CHECK(says("Used By"));
        CHECK_FALSE(label_holds(" more"));
        // They are in one list that scrolls.
        scope.set_mouse(CONJURE_REQUIRE_NOT_NULL(record().find("content")).bounds.centre(), false);
        std::array<bool, SCENES> seen = {};
        for (int page = 0; page < 5; ++page) {
            for (usize index = 0; index < SCENES; ++index) {
                seen[index] = seen[index] || says(std::format("user{}", index));
            }
            frames(scope, panel, editor, 2);
            ImGui::GetIO().AddMouseWheelEvent(0.0f, -1.0f);
            frames(scope, panel, editor, 3);
        }
        for (usize index = 0; index < SCENES; ++index) {
            CAPTURE(index);
            CHECK(seen[index]);
        }

        // The project goes away with the question up: it goes too, and nothing is sent to the next one.
        const std::filesystem::path other = editor.project_directory() / "second";
        editor_test::write_project(other, "second");
        editor.trust_project(other);
        (void) editor.ok("project.open", core::json::object({{"path", other.generic_string()}, {"discard", true}}));
        editor.pump(1);
        REQUIRE(editor.context().project()->description().name == "second");
        const testing::log_capture logs = {};
        SUBCASE("drawn") {
            frames(scope, panel, editor, 3);
            CHECK(record().find(asset_browser_panel::MISSING_DIALOG_KEY) == nullptr);
        }
        SUBCASE("answered before the next draw") {
            panel.confirm_missing_delete(editor.context());
        }
        CHECK_FALSE(panel.has_pending_missing_delete());
        CHECK(logs.count(core::log_level::WARN) == 0);
    }

    TEST_CASE("asset_browser_panel - Remove Anyway names the files that keep a dead link and clears the others") {
        used_files test;
        auto &editor = test.editor;
        const auto sky = test.add_picture("sky.png");
        const auto entity = test.use(sky);
        (void) editor.ok("scene.save");
        // The path in a model's own file can't be cleared. The importer reads only the images that a texture uses.
        const auto model = test.root / "tree.gltf";
        editor_test::write_file_with_folders(
          model, R"({"asset":{"version":"2.0"},"images":[{"uri":"sky.png"}],"textures":[{"source":0}]})"
        );
        const auto written = editor_test::read_text_file(model);
        (void) editor.ok("asset.import", core::json::object({{"source", "tree.gltf"}}));
        REQUIRE(std::filesystem::remove(test.root / "sky.png"));
        const auto id = core::uuid::parse(sky);
        REQUIRE(id.has_value());
        const auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());

        test.delete_file(sky, "assets://sky.png");
        REQUIRE(test.panel.has_pending_missing_delete());
        CHECK(asked() == "Broken Reference");
        CHECK(says("The file sky.png is missing."));
        // Each file stands once, below what happens to it.
        f32 above = 0.0f;
        for (const std::string_view line : {
               "Used By", "test", "The following file will keep a dead link:", "tree.gltf"
             }) {
            CAPTURE(line);
            const auto &shown = CONJURE_REQUIRE_NOT_NULL(line_of(line));
            CHECK(shown.bounds.min.y > above);
            above = shown.bounds.min.y;
        }
        CHECK(button_text("confirm") == "Remove Anyway");
        CHECK(button_text("cancel") == "Cancel");
        // Another picture would not reach the model, which keeps the name in its file.
        CHECK(record().find("alternative") == nullptr);
        SUBCASE("Enter and Escape leave everything as it is") {
            move_key(editor, test.panel, test.scope, ImGuiKey_Enter);
            CHECK(test.panel.has_pending_missing_delete());
            move_key(editor, test.panel, test.scope, ImGuiKey_Escape);
            CHECK_FALSE(test.panel.has_pending_missing_delete());
            CHECK(database.contains(*id));
            CHECK(test.used_by(entity) == sky);
        }
        SUBCASE("Remove Anyway takes the asset off the list, and one Undo brings back what used it") {
            test.press("confirm");
            CHECK(asked().empty());
            CHECK_FALSE(database.contains(*id));
            CHECK(test.used_by(entity).empty());
            CHECK(editor_test::read_text_file(model) == written);
            (void) editor.ok("history.undo");
            CHECK(database.contains(*id));
            CHECK(test.used_by(entity) == sky);
        }
    }

    TEST_CASE("asset_browser_panel - Remove asks by the disk, before any scan has marked the asset") {
        editor_test::headless_editor editor = {};
        const std::filesystem::path file = editor.project_directory() / "assets" / "used.png";
        (void) editor_test::write_tiny_png(file);
        (void) editor.ok("asset.import", core::json::object({{"source", "used.png"}}));
        const std::string used = uuid_of(editor, "used.png");
        (void) editor.ok("entity.create", core::json::object({
          {"name", "Sprite"},
          {"components", core::json::object({
            {"conjure.renderer.sprite", core::json::object({{"texture", used}})}
          })},
        }));
        std::error_code failure = {};
        REQUIRE(std::filesystem::remove(file, failure));
        assets::asset_database &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        const std::optional<assets::asset_id> id = core::uuid::parse(used);
        REQUIRE(id.has_value());
        REQUIRE(database.status_of(*id) != assets::asset_record_status::MISSING_SOURCE);
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        panel.request_delete(editor.context(), used, "assets://used.png");
        frames(scope, panel, editor, 3);
        REQUIRE(panel.has_pending_missing_delete());
        REQUIRE(record().find(asset_browser_panel::MISSING_DIALOG_KEY) != nullptr);
        CHECK(record().text_of(CONJURE_REQUIRE_NOT_NULL(record().find("confirm"))) == "Remove References");
        ImGui::ActivateItemByID(record().find("confirm")->id);
        frames(scope, panel, editor, 3);
        CHECK_FALSE(panel.has_pending_missing_delete());
        CHECK_FALSE(database.contains(*id));
    }

    TEST_CASE("asset_browser_panel - Delete on the open scene whose file is gone says it is the only copy") {
        used_files test;
        auto &editor = test.editor;
        auto &panel = test.panel;
        auto &scope = test.scope;
        (void) editor.create_entity("Kept");
        (void) editor.ok("scene.save");
        const std::string uuid = uuid_of(editor, TEST_SCENE);
        std::error_code failure = {};
        const auto shows_only_copy = []() {
            return says(ONLY_COPY) && says("After Remove, Undo can't bring the scene back.") &&
              !label_holds("Undo restores the file");
        };

        SUBCASE("its own text, and Remove closes the scene") {
            REQUIRE(std::filesystem::remove(test_scene_file(editor), failure));
            panel.request_delete(editor.context(), uuid, TEST_SCENE);
            frames(scope, panel, editor, 2);
            REQUIRE(panel.has_pending_delete());
            CHECK(record().text_of(*record().find(asset_browser_panel::DELETE_DIALOG_KEY)) == "Remove Open Scene");
            CHECK(shows_only_copy());
            CHECK(record().text_of(*record().find("confirm")) == "Remove");
            CHECK(record().text_of(*record().find("cancel")) == "Cancel");
            SUBCASE("Cancel keeps the scene, which Save writes back") {
                ImGui::ActivateItemByID(record().find("cancel")->id);
                frames(scope, panel, editor, 3);
                CHECK(editor.context().has_scene());
                (void) editor.ok("scene.save");
                CHECK(std::filesystem::is_regular_file(test_scene_file(editor)));
            }
            SUBCASE("Remove") {
                ImGui::ActivateItemByID(record().find("confirm")->id);
                frames(scope, panel, editor, 4);
                CHECK_FALSE(panel.has_pending_delete());
                // The project still starts in this scene, and that is asked before anything goes.
                CHECK(asked() == "Broken Reference");
                CHECK(says("The file test is missing."));
                CHECK(says("Project Settings"));
                CHECK(says("Remove References closes the open scene, and Undo can't bring it back."));
                CHECK(editor.context().has_scene());
                test.press("confirm");
                CHECK(asked().empty());
                CHECK_FALSE(editor.context().has_scene());
                (void) editor.ok("history.undo");
                CHECK_FALSE(editor.context().has_scene());
                CHECK_FALSE(std::filesystem::exists(test_scene_file(editor)));
            }
        }
        SUBCASE("a file that goes away while the question is up changes the question instead of the scene") {
            test.delete_file(uuid, TEST_SCENE);
            CHECK(asked() == "Delete File");
            CHECK_FALSE(shows_only_copy());
            test.press("resolution");
            test.press("clear_file");
            REQUIRE(std::filesystem::remove(test_scene_file(editor), failure));
            test.press("confirm");
            // The answer was for a file that was there. Now the scene is the only copy, and the question says so.
            CHECK(asked() == "Remove Open Scene");
            CHECK(panel.has_pending_delete());
            CHECK(shows_only_copy());
            CHECK(editor.context().has_scene());
            // The scene can still be saved.
            test.press("cancel");
            CHECK(asked().empty());
            (void) editor.ok("scene.save");
            CHECK(std::filesystem::is_regular_file(test_scene_file(editor)));
        }
    }

    TEST_CASE("asset_browser_panel - Remove on the open scene names what else uses it before it closes the scene") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("scene.save");
        const std::string uuid = uuid_of(editor, TEST_SCENE);
        // Any reference counts: the other scene names this one where a texture belongs.
        (void) editor.ok("entity.create", core::json::object({
          {"name", "User"},
          {"components", core::json::object({
            {"conjure.renderer.sprite", core::json::object({{"texture", uuid}})}
          })},
        }));
        (void) editor.ok("scene.save_as", core::json::object({{"path", "scenes/user"}}));
        (void) editor.ok("scene.open", core::json::object({{"path", TEST_SCENE}}));
        std::error_code failure = {};
        REQUIRE(std::filesystem::remove(test_scene_file(editor), failure));
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        panel.request_delete(editor.context(), uuid, TEST_SCENE);
        frames(scope, panel, editor, 2);
        ImGui::ActivateItemByID(record().find("confirm")->id);
        frames(scope, panel, editor, 4);
        CHECK_FALSE(panel.has_pending_delete());
        REQUIRE(panel.has_pending_missing_delete());
        CHECK(editor.context().has_scene());
        CHECK(record().find(asset_browser_panel::MISSING_DIALOG_KEY) != nullptr);
        CHECK(says("Used By"));
        CHECK(says("user"));
        CHECK(says("Project Settings"));
        CHECK(says("Remove References closes the open scene, and Undo can't bring it back."));
        ImGui::ActivateItemByID(record().find("confirm")->id);
        frames(scope, panel, editor, 3);
        CHECK_FALSE(panel.has_pending_missing_delete());
        CHECK_FALSE(editor.context().has_scene());
    }

    TEST_CASE("asset_browser_panel - a pending delete is dropped when its scene is no longer the open one") {
        used_files test;
        auto &editor = test.editor;
        auto &panel = test.panel;
        (void) editor.ok("scene.save");
        const std::string uuid = uuid_of(editor, TEST_SCENE);
        test.delete_file(uuid, TEST_SCENE);
        test.press("resolution");
        test.press("clear_file");
        REQUIRE(asked() == "Delete File");
        // The scene is closed from elsewhere while the dialog is up: the question no longer applies, and the
        // old confirmation must not turn into a delete of a file nobody was asked about.
        ImGui::ActivateItemByID(CONJURE_REQUIRE_NOT_NULL(record().find("confirm")).id);
        (void) editor.ok("scene.close");
        frames(test.scope, panel, editor, 3);
        CHECK(asked().empty());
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
        const usize prefab = row_of(editor, panel, scope, "prefabs/cell.prefab.json");
        click_asset_menu(editor, panel, scope, prefab, "instantiate");
        CHECK(editor.context().revision() != revision);
        CHECK(editor.context().undo().size() == undoSteps + 1);

        (void) editor.ok("scene.close", core::json::object({{"discard", true}}));
        REQUIRE_FALSE(editor.context().has_scene());
        frames(scope, panel, editor, 2);
        revision = editor.context().revision();
        {
            const testing::log_capture logs;
            click_asset_menu(editor, panel, scope, prefab, "instantiate");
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
        click(editor, panel, scope, row_of(editor, panel, scope, "one.png"));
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
        right_click(editor, panel, scope, row_of(editor, panel, scope, "prefabs/cell.prefab.json"));
        REQUIRE_FALSE(menu_labels().empty());
        sweep("the context menu");
        // Each of the panel's questions up.
        ImGui::ClosePopupsExceptModals();
        frames(scope, panel, editor, 2);
        const auto leave = [&] {
            ImGui::ActivateItemByID(CONJURE_REQUIRE_NOT_NULL(record().find("cancel")).id);
            frames(scope, panel, editor, 3);
            REQUIRE(asked().empty());
        };
        // The project starts in this scene.
        const std::string scene = uuid_of(editor, TEST_SCENE);
        panel.request_delete(editor.context(), scene, TEST_SCENE);
        frames(scope, panel, editor, 2);
        REQUIRE(record().find(asset_browser_panel::FOLDER_DIALOG_KEY) != nullptr);
        sweep("the question about a used file");
        leave();
        REQUIRE(std::filesystem::remove(test_scene_file(editor)));
        panel.request_delete(editor.context(), scene, TEST_SCENE);
        frames(scope, panel, editor, 2);
        REQUIRE(record().find(asset_browser_panel::DELETE_DIALOG_KEY) != nullptr);
        sweep("the question about the open scene");
        ImGui::ActivateItemByID(CONJURE_REQUIRE_NOT_NULL(record().find("confirm")).id);
        frames(scope, panel, editor, 4);
        REQUIRE(record().find(asset_browser_panel::MISSING_DIALOG_KEY) != nullptr);
        sweep("the question about a missing file");
        leave();
        const testing::temp_directory outside("drop");
        REQUIRE(outside.write_text("notes.txt", "x").has_value());
        const std::array<std::string, 2> drop = {
          dropped_path(outside.path() / "notes.txt"),
          dropped_path(outside.path() / "absent.png"),
        };
        panel.import_files(editor.context(), drop);
        frames(scope, panel, editor, 3);
        REQUIRE(record().find(asset_browser_panel::IMPORT_DIALOG_KEY) != nullptr);
        sweep("the import question");
    }
}
