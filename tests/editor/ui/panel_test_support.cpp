#include "conjure/testing/doctest.h"

#include "ui/panel_test_support.h"

#include "ui/draw_test_support.h"

#include "conjure/core/json/document.h"
#include "conjure/core/vfs/file_system.h"
#include "conjure/editor/kit/kit.h"

#include <imgui_internal.h>

namespace editor_ui_test {

    void activate_text_field(ImGuiID id) {
        ImGui::ActivateItemByID(id);
        ImGui::GetCurrentContext()->NavNextActivateFlags = ImGuiActivateFlags_PreferInput;
    }

    void use_panel_clipboard(std::string_view initial) {
        static std::string sClipboard = {};
        sClipboard = initial;
        ImGui::GetPlatformIO().Platform_GetClipboardTextFn = [](ImGuiContext *) { return sClipboard.c_str(); };
        ImGui::GetPlatformIO().Platform_SetClipboardTextFn = [](ImGuiContext *, const char *text) {
            sClipboard = text != nullptr ? text : "";
        };
    }

    conjure::math::vec2 display_size() noexcept {
        return conjure::math::vec2(PANEL_SIZE.x + 200.0f, PANEL_SIZE.y + 200.0f);
    }

    void draw_panel(
      editor_test::headless_editor &editor,
      conjure::editor::ui::editor_panel &panel,
      conjure::editor::ui::imgui_frame_scope &scope
    ) {
        panel.update(editor.context());
        scope.begin_frame();
        ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f), ImGuiCond_Always);
        ImGui::SetNextWindowSize(PANEL_SIZE, ImGuiCond_Always);
        panel.draw(editor.context());
        scope.end_frame();
    }

    void right_click_row(const conjure::math::vec2 &point, const std::function<void()> &frame) {
        ImGuiIO &io = ImGui::GetIO();
        io.AddMousePosEvent(point.x, point.y);
        frame();
        io.AddMouseButtonEvent(ImGuiMouseButton_Right, true);
        frame();
        io.AddMouseButtonEvent(ImGuiMouseButton_Right, false);
        frame();
        frame();
        io.AddMousePosEvent(-1000.0f, -1000.0f);
    }

    void undo_shortcut(const std::function<void()> &frame) {
        ImGuiIO &io = ImGui::GetIO();
        const auto modifier = io.ConfigMacOSXBehaviors ? ImGuiMod_Super : ImGuiMod_Ctrl;
        io.AddKeyEvent(modifier, true);
        io.AddKeyEvent(ImGuiKey_Z, true);
        frame();
        io.AddKeyEvent(ImGuiKey_Z, false);
        io.AddKeyEvent(modifier, false);
        frame();
    }

    void draw_kit_panel(
      editor_test::headless_editor &editor,
      conjure::editor::ui::editor_panel &panel,
      conjure::editor::ui::imgui_frame_scope &scope,
      conjure::u32 activateId
    ) {
        if (activateId != 0) {
            ImGui::ActivateItemByID(activateId);
        }
        panel.update(editor.context());
        scope.begin_frame();
        {
            const editor_test::kit_frame frame(editor.context());
            ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f), ImGuiCond_Always);
            ImGui::SetNextWindowSize(PANEL_SIZE, ImGuiCond_Always);
            panel.draw(editor.context());
        }
        scope.end_frame();
    }

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    /// <summary>
    /// Register an existing model so the first drag must create the missing prefab.
    /// </summary>
    std::string register_elm(editor_test::headless_editor &editor) {
        constexpr std::string_view MODEL = R"({
          "asset":{"version":"2.0"},
          "nodes":[{"name":"Elm","translation":[2,3,4],"children":[1]},{"name":"Branch"}],
          "scenes":[{"nodes":[0]}],"scene":0
        })";
        auto &files = editor.context().filesystem();
        CONJURE_REQUIRE_OK(files.write_text_file("assets://elm.gltf", MODEL));
        const auto model = editor.ok("asset.import", conjure::core::json::object({{"source", "elm.gltf"}}));
        REQUIRE(model.root()["status"].as_string() == "OK");
        REQUIRE_FALSE(files.exists("assets://elm.prefab.json"));
        return std::string(model.root()["uuid"].as_string());
    }
#endif

    void drop_asset(
      editor_test::headless_editor &editor,
      conjure::editor::ui::editor_panel &panel,
      conjure::editor::ui::imgui_frame_scope &scope,
      std::string_view uuid,
      const conjure::math::vec2 &point,
      const conjure::math::vec2 &size,
      const std::function<void(bool held)> &observe
    ) {
        namespace kit = conjure::editor::kit;
        const auto draw = [&](const conjure::math::vec2 &at, bool held) {
            scope.set_mouse(at, held);
            panel.update(editor.context());
            scope.begin_frame();
            {
                const editor_test::kit_frame frame(editor.context());
                ImGui::SetNextWindowPos(ImVec2(size.x + 20.0f, 0.0f), ImGuiCond_Always);
                ImGui::SetNextWindowSize(ImVec2(260.0f, 280.0f), ImGuiCond_Always);
                if (ImGui::Begin("Assets source")) {
                    kit::grid_view grid("source", {.tiles = 1, .dragSource = true});
                    while (grid.step()) {
                        for (conjure::usize index = grid.first(); index < grid.last(); ++index) {
                            grid.tile(index, {.caption = "Asset", .payload = uuid});
                        }
                    }
                }
                ImGui::End();
                ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f), ImGuiCond_Always);
                ImGui::SetNextWindowSize(ImVec2(size.x, size.y), ImGuiCond_Always);
                panel.draw(editor.context());
            }
            scope.end_frame();
        };
        draw(point, false);
        draw(point, false);
        const auto &record = kit::require_kit().record();
        const kit::record_item *source = nullptr;
        for (const auto &item : record.items()) {
            if (item.kind == kit::widget_kind::GRID_TILE && record.text_of(item) == "Asset") {
                source = &item;
                break;
            }
        }
        const auto from = CONJURE_REQUIRE_NOT_NULL(source).bounds.centre();
        draw(from, false);
        draw(from, true);
        draw(from + conjure::math::vec2(0.0f, 30.0f), true);
        draw(point, true);
        draw(point, true);
        REQUIRE(kit::dragged_tile() == uuid);
        if (observe) {
            observe(true);
        }
        draw(point, false);
        if (observe) {
            observe(false);
        }
        draw(point, false);
        draw(point, false);
        CHECK_FALSE(kit::dragged_tile().has_value());
    }

    ImGuiID item_id(std::string_view window, std::initializer_list<id_part> parts, const char *label) {
        const ImGuiWindow *found = ImGui::FindWindowByName(std::string(window).c_str());
        REQUIRE(found != nullptr);
        ImGuiID seed = found->ID;
        for (const id_part &part : parts) {
            if (const std::string_view *text = std::get_if<std::string_view>(&part); text != nullptr) {
                seed = ImHashStr(text->data(), text->size(), seed);
            } else {
                const int number = std::get<int>(part);
                seed = ImHashData(&number, sizeof(number), seed);
            }
        }
        return ImHashStr(label, 0, seed);
    }

    void activate(
      editor_test::headless_editor &editor,
      conjure::editor::ui::editor_panel &panel,
      conjure::editor::ui::imgui_frame_scope &scope,
      ImGuiID id
    ) {
        ImGui::ActivateItemByID(id);
        draw_panel(editor, panel, scope);
        draw_panel(editor, panel, scope);
    }

    void alt_click(const conjure::math::vec2 &point, const std::function<void()> &frame) {
        ImGuiIO &io = ImGui::GetIO();
        io.AddMousePosEvent(point.x, point.y);
        io.AddKeyEvent(ImGuiMod_Alt, true);
        io.AddKeyEvent(ImGuiKey_LeftAlt, true);
        frame();
        frame();
        io.AddMouseButtonEvent(ImGuiMouseButton_Left, true);
        frame();
        io.AddMouseButtonEvent(ImGuiMouseButton_Left, false);
        frame();
        io.AddKeyEvent(ImGuiMod_Alt, false);
        io.AddKeyEvent(ImGuiKey_LeftAlt, false);
        frame();
        frame();
        io.AddMousePosEvent(-1000.0f, -1000.0f);
    }

    void drag_with_mouse(
      const conjure::math::vec2 &from,
      const conjure::math::vec2 &to,
      const std::function<void()> &frame
    ) {
        ImGuiIO &io = ImGui::GetIO();
        io.AddMousePosEvent(from.x, from.y);
        for (int index = 0; index < DOUBLE_CLICK_PAUSE; ++index) {
            frame();
        }
        io.AddMouseButtonEvent(ImGuiMouseButton_Left, true);
        frame();
        io.AddMousePosEvent(to.x, to.y);
        frame();
        io.AddMouseButtonEvent(ImGuiMouseButton_Left, false);
        frame();
        frame();
    }

    void double_click(const conjure::math::vec2 &point, const std::function<void()> &frame) {
        ImGuiIO &io = ImGui::GetIO();
        io.AddMousePosEvent(point.x, point.y);
        for (int index = 0; index < DOUBLE_CLICK_PAUSE; ++index) {
            frame();
        }
        for (int press = 0; press < 2; ++press) {
            io.AddMouseButtonEvent(ImGuiMouseButton_Left, true);
            frame();
            io.AddMouseButtonEvent(ImGuiMouseButton_Left, false);
            frame();
        }
        frame();
        frame();
    }

    void set_tree_open(std::string_view window, ImGuiID id, bool open) {
        ImGuiWindow *found = ImGui::FindWindowByName(std::string(window).c_str());
        REQUIRE(found != nullptr);
        found->StateStorage.SetInt(id, open ? 1 : 0);
    }

    conjure::usize vertices_coloured(std::string_view window, ImU32 colour) {
        conjure::usize count = 0;
        for (const ImGuiWindow *candidate : ImGui::GetCurrentContext()->Windows) {
            const std::string_view name = candidate->Name;
            const bool inside = name == window || (name.starts_with(window) && name.size() > window.size() &&
              name[window.size()] == '/');
            if (!inside || candidate->DrawList == nullptr) {
                continue;
            }
            for (const ImDrawVert &vertex : candidate->DrawList->VtxBuffer) {
                if (vertex.col == colour) {
                    ++count;
                }
            }
        }
        return count;
    }

    ImU32 packed(const conjure::editor::theme_colour &colour) noexcept {
        return IM_COL32(colour.r, colour.g, colour.b, colour.a);
    }

    std::string shown_text(
      editor_test::headless_editor &editor,
      conjure::editor::ui::editor_panel &panel,
      conjure::editor::ui::imgui_frame_scope &scope
    ) {
        // A frame first, so the capture sees a settled layout.
        draw_panel(editor, panel, scope);
        panel.update(editor.context());
        scope.begin_frame();
        ImGui::Begin("##log");
        ImGui::LogToBuffer();
        // End() finishes (and clears) a log begun in its window; detached from it, the log runs on through the
        // panel's window until LogFinish below.
        ImGui::GetCurrentContext()->LogWindow = nullptr;
        ImGui::End();
        ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f), ImGuiCond_Always);
        ImGui::SetNextWindowSize(PANEL_SIZE, ImGuiCond_Always);
        panel.draw(editor.context());
        const std::string text = ImGui::GetCurrentContext()->LogBuffer.c_str();
        ImGui::LogFinish();
        scope.end_frame();
        return text;
    }
}
