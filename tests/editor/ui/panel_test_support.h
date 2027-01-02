#pragma once

#include "editor_test_support.h"

#include "conjure/core/math.h"
#include "conjure/core/types.h"
#include "conjure/editor/theme.h"
#include "conjure/editor/ui/editor_panel.h"
#include "conjure/editor/ui/imgui_frame_scope.h"

#include <imgui.h>

#include <functional>
#include <initializer_list>
#include <string>
#include <string_view>
#include <variant>

// Helpers of the panel tests that work a panel without a mouse: one frame of a panel in a window pinned at the
// origin, the ImGui id of a widget computed from the ID scopes the panel pushes, a click through
// ImGui::ActivateItemByID, the vertices a window drew in one colour, and the text a frame showed; and those that do
// use the pointer: an Alt + left click at a point (the pin of a property row, editor UX round 2, item 14), a drag with
// the left button and a double click (a column's divider, #327).

namespace editor_ui_test {

    /// <summary>
    /// Ask a panel field to start text input at the next frame, as a keyboard activation does.
    /// </summary>
    void activate_text_field(ImGuiID id);

    /// <summary>
    /// Keep paste and copy inside this test's ImGui context, away from the system clipboard.
    /// </summary>
    void use_panel_clipboard(std::string_view initial);

    /// <summary>
    /// One ID scope on the way to a widget: a string (PushID of text, a tree node's label) or an int (PushID(int)).
    /// </summary>
    using id_part = std::variant<std::string_view, int>;

    /// <summary>
    /// The size of the window draw_panel pins at the origin; the scope's display must hold it.
    /// </summary>
    inline constexpr ImVec2 PANEL_SIZE = ImVec2(560.0f, 1400.0f);

    /// <summary>
    /// The display size of a scope that holds PANEL_SIZE.
    /// </summary>
    [[nodiscard]] conjure::math::vec2 display_size() noexcept;

    /// <summary>
    /// update() and one frame of the panel in a window pinned at the origin with PANEL_SIZE.
    /// </summary>
    void draw_panel(
      editor_test::headless_editor &editor,
      conjure::editor::ui::editor_panel &panel,
      conjure::editor::ui::imgui_frame_scope &scope
    );

    /// <summary>
    /// Right-click a row and settle its context menu.
    /// </summary>
    void right_click_row(const conjure::math::vec2 &point, const std::function<void()> &frame);

    /// <summary>
    /// Press and release the platform undo shortcut across two frames.
    /// </summary>
    void undo_shortcut(const std::function<void()> &frame);

    /// <summary>
    /// The same pinned window inside a kit frame, optionally activating a recorded item by id before the frame.
    /// </summary>
    void draw_kit_panel(
      editor_test::headless_editor &editor,
      conjure::editor::ui::editor_panel &panel,
      conjure::editor::ui::imgui_frame_scope &scope,
      conjure::u32 activateId = 0
    );

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    /// <summary>
    /// Register an existing model so the first drag must create the missing prefab.
    /// </summary>
    [[nodiscard]] std::string register_elm(editor_test::headless_editor &editor);
#endif

    /// <summary>
    /// Carry the UUID from a kit tile into a panel in the same frame. Keep drawing after release to catch
    /// a target handling the delivery twice while ImGui still has the payload.
    /// </summary>
    void drop_asset(
      editor_test::headless_editor &editor,
      conjure::editor::ui::editor_panel &panel,
      conjure::editor::ui::imgui_frame_scope &scope,
      std::string_view uuid,
      const conjure::math::vec2 &point,
      const conjure::math::vec2 &size = conjure::math::vec2(800.0f, 600.0f),
      const std::function<void(bool held)> &observe = {}
    );

    /// <summary>
    /// The id of the widget 'label' inside the window 'window' after the ID scopes 'parts'.
    /// </summary>
    [[nodiscard]] ImGuiID item_id(std::string_view window, std::initializer_list<id_part> parts, const char *label);

    /// <summary>
    /// Clicks a widget by id (ImGui::ActivateItemByID) on the next frame of the panel, then draws one more frame so
    /// the activation ends.
    /// </summary>
    void activate(
      editor_test::headless_editor &editor,
      conjure::editor::ui::editor_panel &panel,
      conjure::editor::ui::imgui_frame_scope &scope,
      ImGuiID id
    );

    /// <summary>
    /// An Alt + left click at 'point', in screen pixels, as a backend sends it: Alt down (its modifier and the left Alt
    /// key) with the pointer at the point for a frame and one more, the left button down for a frame and up for the
    /// next, then Alt up for two frames; 'frame' draws each frame. The pointer then leaves, so nothing stays hovered.
    /// </summary>
    void alt_click(const conjure::math::vec2 &point, const std::function<void()> &frame);

    /// <summary>
    /// A left-button drag from 'from' to 'to', in screen pixels, as a backend sends it: after DOUBLE_CLICK_PAUSE frames
    /// at rest at 'from' (so the press is a click of its own), the button goes down for a frame, the pointer moves to
    /// 'to' for a frame, and the button comes up there for two; 'frame' draws each frame. The pointer stays at 'to'.
    /// </summary>
    void drag_with_mouse(
      const conjure::math::vec2 &from,
      const conjure::math::vec2 &to,
      const std::function<void()> &frame
    );

    /// <summary>
    /// A double click at 'point': after DOUBLE_CLICK_PAUSE frames at rest there, the left button goes down and up
    /// twice, a frame each, then two frames at rest; 'frame' draws each frame. The pointer stays at the point.
    /// </summary>
    void double_click(const conjure::math::vec2 &point, const std::function<void()> &frame);

    /// <summary>
    /// The frames at rest drag_with_mouse and double_click begin with: more than ImGui's double-click time (0.3 s) at
    /// the scope's 1/60 s a frame, so an earlier click does not pair with their first press.
    /// </summary>
    inline constexpr int DOUBLE_CLICK_PAUSE = 20;

    /// <summary>
    /// Opens or closes a tree node of a window for the next frame (its stored state).
    /// </summary>
    void set_tree_open(std::string_view window, ImGuiID id, bool open);

    /// <summary>
    /// Vertices of the last frame in exactly this colour, over the window and its child windows.
    /// </summary>
    [[nodiscard]] conjure::usize vertices_coloured(std::string_view window, ImU32 colour);

    /// <summary>
    /// A theme colour as ImGui packs it.
    /// </summary>
    [[nodiscard]] ImU32 packed(const conjure::editor::theme_colour &colour) noexcept;

    /// <summary>
    /// The text one frame of the panel shows (ImGui's log capture), as draw_panel draws it.
    /// </summary>
    [[nodiscard]] std::string shown_text(
      editor_test::headless_editor &editor,
      conjure::editor::ui::editor_panel &panel,
      conjure::editor::ui::imgui_frame_scope &scope
    );
}
