#include "conjure/testing/doctest.h"

#include "conjure/testing/allocation_scope.h"
#include "conjure/testing/assert_capture.h"

#include "kit/support/kit_test_support.h"
#include "kit/text/bundled_font_support.h"

#include "editor/kit/typography.h"

#include "conjure/core/math.h"
#include "conjure/core/string_utils.h"
#include "conjure/core/types.h"
#include "conjure/editor/kit/containers.h"
#include "conjure/editor/kit/controls.h"
#include "conjure/editor/kit/fields.h"
#include "conjure/editor/kit/kit_context.h"
#include "conjure/editor/kit/popups.h"
#include "conjure/editor/kit/record.h"
#include "conjure/editor/kit/tokens.h"
#include "conjure/editor/kit/views.h"
#include "conjure/editor/kit/widget.h"
#include "conjure/editor/theme.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <array>
#include <cmath>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// popups.h (docs/design/04b_editor_widget_kit.md 3.16.5): the pure layout of menu and list rows; the menu bar, menus,
// submenus and items on ImGui's popup stack, by pointer and keyboard; popup menus and context menus; the popup list of
// rows; modal dialogs with Enter and Escape; the tooltip; and that every one of them is drawn by the kit alone (zero
// canary vertices and zero stock items in every built-in theme at 100 and 150 %) and allocates nothing in steady
// frames.

using namespace conjure;
using namespace conjure::editor;
using namespace conjure::editor::kit;

namespace {
    constexpr std::string_view HINT = "Undo (Ctrl+Z)";
    constexpr std::array<f32, 2> SCALES = {1.0f, 1.5f};
    constexpr const char *MENU_WINDOW = "###Menu_00";
    constexpr const char *SUBMENU_WINDOW = "###Menu_01";
    constexpr const char *MAIN_MENU_BAR = "##MainMenuBar";
    constexpr math::vec2 AWAY = math::vec2(700.0f, 560.0f);

    /*-----------------------------------------------------------------------*/
    // Windows, records and input

    /// <summary>
    /// The tooltip window ImGui opened in the last frame; nullptr when there is none.
    /// </summary>
    [[nodiscard]] const ImGuiWindow *tooltip_window() {
        for (const ImGuiWindow *window : ImGui::GetCurrentContext()->Windows) {
            const bool tooltip = (window->Flags & ImGuiWindowFlags_Tooltip) != 0;
            if (tooltip && window->Active) {
                return window;
            }
        }
        return nullptr;
    }

    [[nodiscard]] const record_item *label_with(kit_test::kit_test_frame &frame, std::string_view text) {
        for (const record_item &item : frame.kit().record().items()) {
            if (item.kind == widget_kind::LABEL && frame.kit().record().text_of(item) == text) {
                return &item;
            }
        }
        return nullptr;
    }

    /// <summary>
    /// The window of this name when the last frame began and showed it (a popup's first frame is hidden while it is
    /// measured); nullptr otherwise.
    /// </summary>
    [[nodiscard]] ImGuiWindow *shown_window(const char *name) {
        ImGuiWindow *window = ImGui::FindWindowByName(name);
        if (window == nullptr || !window->Active || window->Hidden) {
            return nullptr;
        }
        return window;
    }

    /// <summary>
    /// The window ImGui's BeginPopupEx gives a popup id, when it shows.
    /// </summary>
    [[nodiscard]] ImGuiWindow *popup_window(u32 id) {
        std::array<char, 20> name = {};
        ImFormatString(name.data(), name.size(), "##Popup_%08x", id);
        return shown_window(name.data());
    }

    /// <summary>
    /// The id a key gets in the kit test window's own id stack (as widget_id inside a frame).
    /// </summary>
    [[nodiscard]] u32 kit_id(std::string_view key) {
        ImGuiWindow *window = ImGui::FindWindowByName("Kit");
        REQUIRE(window != nullptr);
        return window->GetID(key.data(), key.data() + key.size());
    }

    /// <summary>
    /// Bakes the bundled fonts, so texts draw glyphs (without fonts the typography draws none); the widgets then
    /// measure with the typography's metrics.
    /// </summary>
    void load_fonts(kit_test::kit_test_frame &frame) {
        const std::array<std::filesystem::path, 1> folders = {editor_test::bundled_font_folder()};
        CONJURE_REQUIRE_OK(frame.kit().type().try_rebuild(kit_test::builtin("Midnight"), 1.0f, folders));
    }

    [[nodiscard]] rect bounds_of(const ImGuiWindow &window) {
        return rect::at(math::vec2(window.Pos.x, window.Pos.y), math::vec2(window.Size.x, window.Size.y));
    }

    [[nodiscard]] const record_item *find(kit_test::kit_test_frame &frame, std::string_view key) {
        return frame.kit().record().find(key);
    }

    [[nodiscard]] std::string_view text_of(kit_test::kit_test_frame &frame, std::string_view key) {
        const record_item *item = find(frame, key);
        return item != nullptr ? frame.kit().record().text_of(*item) : std::string_view();
    }

    /// <summary>
    /// Every recorded item of a key, in submission order.
    /// </summary>
    [[nodiscard]] std::vector<record_item> all_of(kit_test::kit_test_frame &frame, std::string_view key) {
        std::vector<record_item> found = {};
        for (const record_item &item : frame.kit().record().items()) {
            if (frame.kit().record().key_of(item) == key) {
                found.push_back(item);
            }
        }
        return found;
    }

    /// <summary>
    /// The centre of a recorded item; fails the case when it is missing.
    /// </summary>
    [[nodiscard]] math::vec2 centre_of(kit_test::kit_test_frame &frame, std::string_view key) {
        const record_item *item = find(frame, key);
        REQUIRE(item != nullptr);
        return item->bounds.centre();
    }

    /// <summary>
    /// Draws 'count' frames of 'body'.
    /// </summary>
    void frames(kit_test::kit_test_frame &frame, const std::function<void()> &body, i32 count = 1) {
        for (i32 index = 0; index < count; ++index) {
            (void) frame.frame(body);
        }
    }

    /// <summary>
    /// A left click at 'at': the pointer moves there, the button goes down in one frame and up in the next, then one
    /// frame more lets what the click opened appear.
    /// </summary>
    void click(kit_test::kit_test_frame &frame, const math::vec2 &at, const std::function<void()> &body) {
        frame.set_mouse(at, false);
        frames(frame, body);
        frame.set_mouse(at, true);
        frames(frame, body);
        frame.set_mouse(at, false);
        frames(frame, body);
    }

    /// <summary>
    /// A right click at 'at': the button goes down in one frame and up in the next.
    /// </summary>
    void right_click(kit_test::kit_test_frame &frame, const math::vec2 &at, const std::function<void()> &body) {
        frame.set_mouse(at, false);
        frames(frame, body);
        ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Right, true);
        frames(frame, body);
        ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Right, false);
        frames(frame, body);
    }

    /// <summary>
    /// A key that goes down in one frame and up in the next.
    /// </summary>
    void press(kit_test::kit_test_frame &frame, ImGuiKey key, const std::function<void()> &body) {
        kit_test::key(key, true);
        frames(frame, body);
        kit_test::key(key, false);
        frames(frame, body);
    }

    void enable_keyboard() {
        ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    }

    /// <summary>
    /// The vertices of a draw list in exactly this colour whose position lies inside 'area' (edges included).
    /// </summary>
    [[nodiscard]] usize vertices_in(const ImDrawList &list, const theme_colour &colour, const rect &area) {
        const ImU32 packed = IM_COL32(colour.r, colour.g, colour.b, colour.a);
        usize count = 0;
        for (const ImDrawVert &vertex : list.VtxBuffer) {
            const bool across = vertex.pos.x >= area.min.x && vertex.pos.x <= area.max.x;
            const bool down = vertex.pos.y >= area.min.y && vertex.pos.y <= area.max.y;
            if (vertex.col == packed && across && down) {
                ++count;
            }
        }
        return count;
    }

    [[nodiscard]] bool inside(const ImDrawVert &vertex, const rect &area) noexcept {
        const bool across = vertex.pos.x >= area.min.x && vertex.pos.x <= area.max.x;
        const bool down = vertex.pos.y >= area.min.y && vertex.pos.y <= area.max.y;
        return across && down;
    }

    [[nodiscard]] ImU32 packed_colour(const theme_colour &colour) noexcept {
        return IM_COL32(colour.r, colour.g, colour.b, colour.a);
    }

    /// <summary>
    /// The bounding rectangle of a draw list's vertices in exactly this colour inside 'area' (edges included); nullopt
    /// when there are none.
    /// </summary>
    [[nodiscard]] std::optional<rect> bounds_in(const ImDrawList &list, ImU32 colour, const rect &area) {
        std::optional<rect> found = std::nullopt;
        for (const ImDrawVert &vertex : list.VtxBuffer) {
            if (vertex.col != colour || !inside(vertex, area)) {
                continue;
            }
            const math::vec2 at(vertex.pos.x, vertex.pos.y);
            if (!found.has_value()) {
                found = rect{at, at};
                continue;
            }
            found->min = math::vec2(std::min(found->min.x, at.x), std::min(found->min.y, at.y));
            found->max = math::vec2(std::max(found->max.x, at.x), std::max(found->max.y, at.y));
        }
        return found;
    }

    /// <summary>
    /// The index of the first (or the last) vertex of a draw list in exactly this colour inside 'area'; -1 when none:
    /// what was painted over what.
    /// </summary>
    [[nodiscard]] int first_vertex_in(const ImDrawList &list, ImU32 colour, const rect &area) {
        for (int index = 0; index < list.VtxBuffer.Size; ++index) {
            if (list.VtxBuffer[index].col == colour && inside(list.VtxBuffer[index], area)) {
                return index;
            }
        }
        return -1;
    }

    [[nodiscard]] int last_vertex_in(const ImDrawList &list, ImU32 colour, const rect &area) {
        for (int index = list.VtxBuffer.Size - 1; index >= 0; --index) {
            if (list.VtxBuffer[index].col == colour && inside(list.VtxBuffer[index], area)) {
                return index;
            }
        }
        return -1;
    }

    /// <summary>
    /// The column a window's vertical scrollbar takes, as ImGui lays it out.
    /// </summary>
    [[nodiscard]] rect scrollbar_column(ImGuiWindow &window) {
        const ImRect column = ImGui::GetWindowScrollbarRect(&window, ImGuiAxis_Y);
        return rect{math::vec2(column.Min.x, column.Min.y), math::vec2(column.Max.x, column.Max.y)};
    }

    /// <summary>
    /// Rolls the mouse wheel down over 'at', a notch a frame, until 'window' scrolled as far as it goes (at most 40
    /// notches).
    /// </summary>
    void wheel_to_end(
      kit_test::kit_test_frame &frame,
      const ImGuiWindow &window,
      const math::vec2 &at,
      const std::function<void()> &body
    ) {
        frame.set_mouse(at, false);
        frames(frame, body);
        for (int notch = 0; notch < 40 && (window.Scroll.y < window.ScrollMax.y || window.ScrollMax.y <= 0.0f);
             ++notch) {
            ImGui::GetIO().AddMouseWheelEvent(0.0f, -1.0f);
            frames(frame, body);
        }
        frames(frame, body);
    }

    /// <summary>
    /// The id a title of the main menu bar gets: its key under the bar's "##MenuBar" scope, as ImGui's BeginMenu.
    /// </summary>
    [[nodiscard]] u32 title_id(std::string_view key) {
        const ImGuiWindow *bar = ImGui::FindWindowByName(MAIN_MENU_BAR);
        REQUIRE(bar != nullptr);
        const ImGuiID scope = ImHashStr("##MenuBar", 0, bar->ID);
        return ImHashStr(key.data(), key.size(), scope);
    }

    /*-----------------------------------------------------------------------*/
    // Fixtures

    /// <summary>
    /// A main menu bar with a File menu (an item with a shortcut, a separator, a submenu, a disabled item and an item
    /// in the error tone) and an Edit menu (a checked item, an item with an icon).
    /// </summary>
    struct main_menu {
        bool saved = false;
        bool picked = false;
        bool locked = false;
        bool quit = false;
        bool toggled = false;
        bool iconPressed = false;
        bool checked = true;
        bool fileEnabled = true;
        bool recentEnabled = true;
        i32 fileBodies = 0;             // frames the File menu's body ran in
        i32 recentBodies = 0;           // frames the Recent projects submenu's body ran in

        void draw() {
            const menu_bar bar;
            if (!bar.open()) {
                return;
            }
            if (const menu file("File", {.label = "File", .enabled = fileEnabled}); file.open()) {
                ++fileBodies;
                saved = menu_item("Save scene", {.label = "Save scene", .shortcut = "Ctrl+S"}) || saved;
                menu_separator();
                const menu_props recentProps = {.label = "Recent projects", .enabled = recentEnabled};
                if (const menu recent("Recent projects", recentProps); recent.open()) {
                    ++recentBodies;
                    picked = menu_item("Alpha", {.label = "Alpha"}) || picked;
                    (void) menu_item("Beta", {.label = "Beta"});
                }
                locked = menu_item("Locked", {.label = "Locked", .enabled = false}) || locked;
                quit = menu_item("Quit", {.label = "Quit", .emphasis = tone::ERR}) || quit;
            }
            if (const menu edit("Edit", {.label = "Edit"}); edit.open()) {
                toggled = menu_item("Code ligatures", {.label = "Code ligatures", .checked = checked}) || toggled;
                iconPressed = menu_item("Undo", {.label = "Undo", .icon = "history.undo"}) || iconPressed;
            }
        }
    };

    /// <summary>
    /// Opens the File menu with a click on its title and draws until it shows.
    /// </summary>
    void open_file_menu(kit_test::kit_test_frame &frame, const std::function<void()> &body) {
        frames(frame, body, 2);
        click(frame, centre_of(frame, "File"), body);
        frames(frame, body);
        REQUIRE(shown_window(MENU_WINDOW) != nullptr);
    }

    /// <summary>
    /// A pill-like button that opens a popup list of 'rows' below it, with the list's last choice.
    /// </summary>
    struct list_fixture {
        rect anchor = rect::at(math::vec2(200.0f, 60.0f), math::vec2(110.0f, 26.0f));
        std::vector<list_row> rows = {};
        popup_list_props props = {};
        std::optional<usize> chosen = std::nullopt;
        i32 choices = 0;
        bool listOpen = false;

        void draw() {
            if (button("pill", {.label = "Persist 3", .emphasis = tone::PERSIST}, anchor)) {
                open_popup("pins");
            }
            popup_list_props shown = props;
            shown.anchor = anchor;
            const std::optional<usize> row = popup_list("pins", rows, shown);
            listOpen = is_popup_open("pins");
            if (row.has_value()) {
                chosen = row;
                ++choices;
            }
        }
    };

    [[nodiscard]] std::vector<record_item> list_rows(kit_test::kit_test_frame &frame) {
        return all_of(frame, "row");
    }

    /// <summary>
    /// A dialog with a title, a line of text, an optional text field and a popup list, and the button row, opened by a
    /// button; the choices it reported, in order.
    /// </summary>
    struct dialog_fixture {
        rect opener = rect::at(math::vec2(20.0f, 20.0f), math::vec2(100.0f, 26.0f));
        dialog_buttons buttonRow = {.confirm = "Save", .alternative = "Discard", .cancel = "Cancel"};
        std::string path = "scenes/level";
        std::string text = "Save the changes to the scene?";
        std::vector<list_row> rows = {list_row{.text = "One"}, list_row{.text = "Two"}};
        std::vector<dialog_choice> choices = {};
        std::optional<usize> listChoice = std::nullopt;
        f32 minWidth = DIALOG_MIN_WIDTH;
        std::string note = {};
        edit_result edit = {};
        bool withField = false;
        bool focusField = false;        // the field takes the focus as the dialog appears
        bool withList = false;
        bool closeOnChoice = true;
        bool dialogOpen = false;
        bool appeared = false;

        void draw() {
            if (button("open", {.label = "Open"}, opener)) {
                open_popup("unsaved");
            }
            modal_dialog dialog("unsaved", {.title = "Unsaved changes", .minWidth = minWidth, .note = note});
            dialogOpen = dialog.open();
            if (!dialog.open()) {
                return;
            }
            appeared = appeared || dialog.appearing();
            label({.text = text});
            if (withField) {
                const edit_result result = text_field("path", path, {.takeFocus = focusField && dialog.appearing()});
                edit.started = edit.started || result.started;
                edit.committed = edit.committed || result.committed;
                edit.cancelled = edit.cancelled || result.cancelled;
            }
            if (withList) {
                if (button("choose", {.label = "Choose"})) {
                    open_popup("choices");
                }
                const std::optional<usize> row = popup_list("choices", rows);
                if (row.has_value()) {
                    listChoice = row;
                }
            }
            const dialog_choice choice = dialog.buttons(buttonRow);
            if (choice != dialog_choice::NONE) {
                choices.push_back(choice);
                if (closeOnChoice) {
                    dialog.close();
                }
            }
        }
    };

    /// <summary>
    /// Opens the fixture's dialog with a click on its opener and draws until it has settled (ImGui's dim takes ten
    /// frames to reach its colour).
    /// </summary>
    void open_dialog(kit_test::kit_test_frame &frame, const std::function<void()> &body) {
        frames(frame, body, 2);
        click(frame, rect::at(math::vec2(20.0f, 20.0f), math::vec2(100.0f, 26.0f)).centre(), body);
        frames(frame, body, 12);
    }
}

TEST_SUITE("editor/kit/popups") {
    /*=======================================================================*/
    // Pure layout

    TEST_CASE("popup_px and menu_bar_height - the popup constants and the bar at the kit's scale") {
        const token_set tokens = make_token_set(kit_test::builtin("Midnight"));
        const token_set larger = make_token_set(kit_test::builtin("Midnight"), 1.5f);
        CHECK(popup_px(POPUP_PADDING, tokens) == 4.0f);
        CHECK(popup_px(POPUP_PADDING, larger) == 6.0f);
        CHECK(popup_px(MENU_BAR_GAP, larger) == 3.0f);
        CHECK(popup_px(0.0f, larger) == 0.0f);
        // The mockup's 26 px bar with its 1 px line below it (3.16.3), 27 in all at 100 %.
        CHECK(menu_bar_height(tokens) == 27.0f);
        CHECK(menu_bar_height(larger) == larger.px(metric::MENU_BAR) + larger.px(metric::LINE_WIDTH));
    }

    TEST_CASE("dialog_body_span_of - a least-width dialog's body up to DIALOG_MAX_SHARE of the work area's") {
        const token_set tokens = make_token_set(kit_test::builtin("Midnight"));
        // 420 less DIALOG_PADDING 12 at each side; three quarters of 1280 less the same.
        CHECK(dialog_body_span_of(420.0f, 1280.0f, tokens) == dialog_body_span{.least = 396.0f, .most = 936.0f});
        CHECK(dialog_body_span_of(420.0f, 1281.0f, tokens).most == 936.0f);
        // A work area too narrow for the least width keeps it.
        CHECK(dialog_body_span_of(420.0f, 400.0f, tokens) == dialog_body_span{.least = 396.0f, .most = 396.0f});
        CHECK(dialog_body_span_of(420.0f, -5.0f, tokens).most == 396.0f);
        CHECK(dialog_body_span_of(-1.0f, 0.0f, tokens) == dialog_body_span{});
        // At 150 %: 630 less 18 at each side; the share is of the work area's pixels, so it does not scale.
        const token_set larger = make_token_set(kit_test::builtin("Midnight"), 1.5f);
        CHECK(dialog_body_span_of(420.0f, 1920.0f, larger) == dialog_body_span{.least = 594.0f, .most = 1404.0f});
        // Without a kit context there is no work area to measure: no span.
        REQUIRE(current() == nullptr);
        CHECK(dialog_body_span_of(420.0f) == dialog_body_span{});
    }

    TEST_CASE("menu_row_width - padding, the optional columns, the label and the shortcut after its gap") {
        const token_set tokens = make_token_set(kit_test::builtin("Midnight"));
        // PAD_CONTROL 10 on each side of the label.
        CHECK(menu_row_width(50.0f, 0.0f, {}, tokens) == 70.0f);
        // The shortcut after MENU_SHORTCUT_GAP (16).
        CHECK(menu_row_width(50.0f, 30.0f, {}, tokens) == 116.0f);
        // The icon column: ICON 14 and GAP_ROW 6; the mark column: GAP_ROW 6 and ICON_SMALL 12.
        CHECK(menu_row_width(50.0f, 0.0f, {.icon = true}, tokens) == 90.0f);
        CHECK(menu_row_width(50.0f, 0.0f, {.mark = true}, tokens) == 88.0f);
        CHECK(menu_row_width(50.0f, 30.0f, {.icon = true, .mark = true}, tokens) == 154.0f);
        // A negative label counts as none.
        CHECK(menu_row_width(-5.0f, 0.0f, {}, tokens) == 20.0f);
        const token_set larger = make_token_set(kit_test::builtin("Midnight"), 1.5f);
        CHECK(menu_row_width(50.0f, 0.0f, {}, larger) == 50.0f + larger.px(metric::PAD_CONTROL) * 2.0f);
    }

    TEST_CASE("arrange_menu_row - icon at the start, mark at the end, the shortcut right-aligned before it") {
        const token_set tokens = make_token_set(kit_test::builtin("Midnight"));
        const rect row = rect::at(math::vec2(100.0f, 50.0f), math::vec2(200.0f, 22.0f));
        const menu_row_parts parts = arrange_menu_row(row, 30.0f, {.icon = true, .mark = true}, tokens);
        CHECK(parts.icon == rect::at(math::vec2(110.0f, 54.0f), math::vec2(14.0f, 14.0f)));
        CHECK(parts.mark == rect{math::vec2(278.0f, 50.0f), math::vec2(290.0f, 72.0f)});
        CHECK(parts.shortcut == rect{math::vec2(242.0f, 50.0f), math::vec2(272.0f, 72.0f)});
        CHECK(parts.label == rect{math::vec2(130.0f, 50.0f), math::vec2(226.0f, 72.0f)});

        // Without columns or a shortcut the label takes the row inside its padding, and the parts are empty.
        const menu_row_parts plain = arrange_menu_row(row, 0.0f, {}, tokens);
        CHECK(plain.icon.empty());
        CHECK(plain.mark.empty());
        CHECK(plain.shortcut.empty());
        CHECK(plain.label == rect{math::vec2(110.0f, 50.0f), math::vec2(290.0f, 72.0f)});

        // A row narrower than its parts leaves the label nothing, never an inverted rectangle.
        const rect narrow = rect::at(math::vec2(0.0f, 0.0f), math::vec2(40.0f, 22.0f));
        const menu_row_parts squeezed = arrange_menu_row(narrow, 30.0f, {.icon = true, .mark = true}, tokens);
        CHECK(squeezed.label.width() == 0.0f);
        CHECK(squeezed.label.min.x == 30.0f);
    }

    TEST_CASE("measure - a bar title and a menu item at their natural sizes") {
        const token_set tokens = make_token_set(kit_test::builtin("Midnight"));
        const fixed_text_metrics metrics;
        // CONTROL is 12 px: 7.2 px a character.
        const math::vec2 title = measure(menu_props{.label = "File"}, metrics, tokens);
        CHECK(title.x == doctest::Approx(4.0f * 7.2f + 20.0f));
        CHECK(title.y == 22.0f);
        const math::vec2 item = measure(menu_item_props{.label = "Save", .shortcut = "Ctrl+S"}, metrics, tokens);
        CHECK(item.x == doctest::Approx(menu_row_width(4.0f * 7.2f, 6.0f * 7.2f, {}, tokens)));
        CHECK(item.y == 22.0f);
        const menu_item_props both = {.label = "Save", .icon = "history.undo", .checked = true};
        const math::vec2 columns = measure(both, metrics, tokens);
        CHECK(columns.x == doctest::Approx(menu_row_width(4.0f * 7.2f, 0.0f, {.icon = true, .mark = true}, tokens)));
    }

    TEST_CASE("arrange_list_row - the detail keeps its width while both fit, at least half when they do not") {
        const token_set tokens = make_token_set(kit_test::builtin("Midnight"));
        const fixed_text_metrics metrics;
        // BODY and MONO are 12 px: 7.2 px a character.
        const list_row row = {.text = "Player", .detail = "1.25"};
        const rect wide = rect::at(math::vec2(0.0f, 0.0f), math::vec2(300.0f, 22.0f));
        const list_row_parts fits = arrange_list_row(row, wide, metrics, tokens);
        CHECK(fits.icon.empty());
        CHECK(fits.detail.max.x == 290.0f);
        CHECK(fits.detail.width() == doctest::Approx(4.0f * 7.2f));
        CHECK(fits.text.min.x == 10.0f);
        CHECK(fits.text.max.x == doctest::Approx(fits.detail.min.x - 16.0f));

        // Too long for both: the detail keeps half of what they share, the text the rest.
        const list_row longer = {.text = "Player > Transform > position", .detail = "(1.00, 2.00, 3.00, 4.00)"};
        const rect narrow = rect::at(math::vec2(0.0f, 0.0f), math::vec2(156.0f, 22.0f));
        const list_row_parts cut = arrange_list_row(longer, narrow, metrics, tokens);
        const f32 shared = 156.0f - 20.0f - 16.0f;
        CHECK(cut.detail.width() == doctest::Approx(shared * 0.5f));
        CHECK(cut.text.width() == doctest::Approx(shared * 0.5f));

        // A short text leaves the detail the rest, more than half.
        const list_row shortText = {.text = "A", .detail = "(1.00, 2.00, 3.00, 4.00)"};
        const list_row_parts generous = arrange_list_row(shortText, narrow, metrics, tokens);
        CHECK(generous.detail.width() == doctest::Approx(shared - 7.2f));

        // An icon comes first; without a detail the text takes the rest.
        const list_row iconRow = {.text = "Player", .icon = "entity.scene"};
        const list_row_parts withIcon = arrange_list_row(iconRow, wide, metrics, tokens);
        CHECK(withIcon.icon == rect::at(math::vec2(10.0f, 4.0f), math::vec2(14.0f, 14.0f)));
        CHECK(withIcon.text == rect{math::vec2(30.0f, 0.0f), math::vec2(290.0f, 22.0f)});
        CHECK(withIcon.detail.empty());

        // No room at all: empty rectangles, never inverted ones.
        const rect none = rect::at(math::vec2(0.0f, 0.0f), math::vec2(5.0f, 22.0f));
        const list_row_parts nothing = arrange_list_row(longer, none, metrics, tokens);
        CHECK(nothing.text.width() >= 0.0f);
        CHECK(nothing.detail.width() >= 0.0f);
    }

    TEST_CASE("popup_list_size - the widest row, the anchor's width at least, maxWidth at most, the visible rows") {
        const token_set tokens = make_token_set(kit_test::builtin("Midnight"));
        const fixed_text_metrics metrics;
        const std::array<list_row, 3> rows = {
            list_row{.text = "A"},
            list_row{.text = "Player", .detail = "1.25"},
            list_row{.text = "B"},
        };
        const f32 widest = measure(rows[1], metrics, tokens).x;
        CHECK(widest == doctest::Approx(20.0f + 6.0f * 7.2f + 16.0f + 4.0f * 7.2f));
        CHECK(measure(rows[0], metrics, tokens).y == 22.0f);

        const math::vec2 size = popup_list_size(rows, {}, 0.0f, 6.0f, metrics, tokens);
        CHECK(size.x == doctest::Approx(widest + 8.0f));
        CHECK(size.y == 3.0f * 22.0f + 8.0f);
        // At least the anchor's width.
        CHECK(popup_list_size(rows, {}, 400.0f, 6.0f, metrics, tokens).x == 400.0f);
        // At most maxWidth, unless the anchor is wider.
        CHECK(popup_list_size(rows, {.maxWidth = 50.0f}, 0.0f, 6.0f, metrics, tokens).x == 50.0f);
        CHECK(popup_list_size(rows, {.maxWidth = 50.0f}, 80.0f, 6.0f, metrics, tokens).x == 80.0f);
        // Past the visible rows it scrolls: the height stops and the scrollbar's width is added.
        const math::vec2 scrolled = popup_list_size(rows, {.visibleRows = 2}, 0.0f, 6.0f, metrics, tokens);
        CHECK(scrolled.y == 2.0f * 22.0f + 8.0f);
        CHECK(scrolled.x == doctest::Approx(widest + 8.0f + 6.0f));
        // Zero visible rows counts as one.
        CHECK(popup_list_size(rows, {.visibleRows = 0}, 0.0f, 6.0f, metrics, tokens).y == 22.0f + 8.0f);
        // Without rows: the empty line, one row tall.
        const math::vec2 empty = popup_list_size({}, {.empty = "No pins"}, 0.0f, 6.0f, metrics, tokens);
        CHECK(empty.x == std::ceil(20.0f + 7.0f * 7.2f + 8.0f));
        CHECK(empty.y == 22.0f + 8.0f);
        // At 150 %.
        const token_set larger = make_token_set(kit_test::builtin("Midnight"), 1.5f);
        CHECK(popup_list_size(rows, {}, 0.0f, 6.0f, metrics, larger).y == 3.0f * larger.px(metric::ROW) + 12.0f);
    }

    TEST_CASE("measure - a dialog's button row: its buttons GAP_ROW apart, nothing without buttons") {
        const token_set tokens = make_token_set(kit_test::builtin("Midnight"));
        const fixed_text_metrics metrics;
        CHECK(measure(dialog_buttons{}, metrics, tokens) == math::vec2(0.0f, 0.0f));
        const button_props save = {.label = "Save", .look = button_look::PRIMARY};
        const button_props discard = {.label = "Discard"};
        const button_props cancel = {.label = "Cancel"};
        const f32 two = measure(save, metrics, tokens).x + 6.0f + measure(cancel, metrics, tokens).x;
        const math::vec2 row = measure(dialog_buttons{.confirm = "Save", .cancel = "Cancel"}, metrics, tokens);
        CHECK(row.x == doctest::Approx(two));
        CHECK(row.y == 26.0f);
        const dialog_buttons all = {.confirm = "Save", .alternative = "Discard", .cancel = "Cancel"};
        const f32 three = two + 6.0f + measure(discard, metrics, tokens).x;
        CHECK(measure(all, metrics, tokens).x == doctest::Approx(three));
        dialog_buttons four = all;
        four.extra = "Save As...";
        const button_props extra = {.label = "Save As..."};
        CHECK(measure(four, metrics, tokens).x == doctest::Approx(three + 6.0f + measure(extra, metrics, tokens).x));
    }

    TEST_CASE("to_string - context targets and dialog choices") {
        CHECK(to_string(context_target::ITEM) == "item");
        CHECK(to_string(context_target::WINDOW) == "window");
        CHECK(to_string(context_target::NONE) == "none");
        CHECK(to_string(static_cast<context_target>(9)).empty());
        CHECK(to_string(dialog_choice::NONE) == "none");
        CHECK(to_string(dialog_choice::CONFIRM) == "confirm");
        CHECK(to_string(dialog_choice::ALTERNATIVE) == "alternative");
        CHECK(to_string(dialog_choice::CANCEL) == "cancel");
        CHECK(to_string(dialog_choice::EXTRA) == "extra");
        CHECK(to_string(static_cast<dialog_choice>(9)).empty());
    }

    /*=======================================================================*/
    // The menu bar and menus

    TEST_CASE("menu_bar - ImGui's main menu bar, MENU_BAR plus its edge, titles from the padding and a gap apart") {
        for (const f32 scale : SCALES) {
            CAPTURE(scale);
            kit_test::kit_test_frame frame;
            const fixed_text_metrics metrics;
            frame.kit().set_metrics(&metrics);
            frame.kit().apply_theme(kit_test::builtin("Midnight"), scale);
            const token_set &tokens = frame.kit().tokens();
            main_menu menus;
            const std::function<void()> body = [&] {
                menus.draw();
            };
            frames(frame, body, 2);
            const ImGuiWindow *bar = shown_window(MAIN_MENU_BAR);
            REQUIRE(bar != nullptr);
            CHECK(bar->Size.y == menu_bar_height(tokens));
            CHECK(bar->Pos.y == 0.0f);
            const record_item *record = find(frame, "menu_bar");
            REQUIRE(record != nullptr);
            CHECK(record->kind == widget_kind::CONTAINER);
            CHECK(record->bounds.height() == menu_bar_height(tokens));
            CHECK(record->line == colour_token::LINE2);
            // The edge is line2 across the bar's last pixel row.
            const f32 height = menu_bar_height(tokens);
            const rect edge{math::vec2(0.0f, height - tokens.px(metric::LINE_WIDTH)), math::vec2(800.0f, height)};
            CHECK(vertices_in(*bar->DrawList, tokens.colour(colour_token::LINE2), edge) >= 4);

            const record_item *file = find(frame, "File");
            const record_item *edit = find(frame, "Edit");
            REQUIRE(file != nullptr);
            REQUIRE(edit != nullptr);
            CHECK(file->kind == widget_kind::MENU);
            CHECK(edit->kind == widget_kind::MENU);
            const math::vec2 fileSize = measure(menu_props{.label = "File"}, metrics, tokens);
            CHECK(file->bounds.min.x == popup_px(MENU_BAR_PADDING, tokens));
            CHECK(file->bounds.size() == fileSize);
            CHECK(file->bounds.min.y == centre_in(0.0f, tokens.px(metric::MENU_BAR), fileSize.y));
            CHECK(edit->bounds.min.x == doctest::Approx(file->bounds.max.x + popup_px(MENU_BAR_GAP, tokens)));
            CHECK(frame.kit().record().text_of(*file) == "File");
            // Ghost titles: clear at rest, in CONTROL and text.
            CHECK(file->fill == colour_token::CLEAR);
            CHECK(file->text == colour_token::BODY_TEXT);
            CHECK(file->role == type_role::CONTROL);
            CHECK(shown_window(MENU_WINDOW) == nullptr);
            // The bars submitted after it go under it.
            CHECK(ImGui::GetMainViewport()->WorkPos.y == menu_bar_height(tokens));
            frame.kit().set_metrics(nullptr);
        }
    }

    TEST_CASE("menu - a click on a title opens its menu below the bar, a second click closes it") {
        kit_test::kit_test_frame frame;
        main_menu menus;
        const std::function<void()> body = [&] {
            menus.draw();
        };
        open_file_menu(frame, body);
        ImGuiWindow *popup = shown_window(MENU_WINDOW);
        REQUIRE(popup != nullptr);
        const record_item *file = find(frame, "File");
        REQUIRE(file != nullptr);
        // Below the bar's edge, from the title's left edge; the open title keeps the hovered fill.
        CHECK(popup->Pos.y == menu_bar_height(frame.kit().tokens()));
        CHECK(popup->Pos.x == file->bounds.min.x);
        CHECK(file->fill == colour_token::GHOST_HOVERED);
        // The kit's items with ImGui's ids: the popup window's id stack, as ImGui's MenuItem gives a label.
        const record_item *save = find(frame, "Save scene");
        REQUIRE(save != nullptr);
        CHECK(save->id == popup->GetID("Save scene"));
        CHECK(text_of(frame, "Save scene") == "Save scene Ctrl+S");
        // Rows inset POPUP_PADDING, CONTROL_TINY tall, one under the other.
        CHECK(save->bounds.min.x == popup->Pos.x + 4.0f);
        CHECK(save->bounds.min.y == popup->Pos.y + 4.0f);
        CHECK(save->bounds.height() == 22.0f);

        click(frame, centre_of(frame, "File"), body);
        frames(frame, body);
        CHECK(shown_window(MENU_WINDOW) == nullptr);
        CHECK_FALSE(menus.saved);
    }

    TEST_CASE("menu - the title's id is ImGui's BeginMenu id, so activating it by id opens the menu") {
        kit_test::kit_test_frame frame;
        main_menu menus;
        const std::function<void()> body = [&] {
            menus.draw();
        };
        frames(frame, body, 2);
        const record_item *edit = find(frame, "Edit");
        REQUIRE(edit != nullptr);
        CHECK(edit->id == title_id("Edit"));
        ImGui::ActivateItemByID(title_id("Edit"));
        frames(frame, body, 3);
        REQUIRE(shown_window(MENU_WINDOW) != nullptr);
        CHECK(find(frame, "Code ligatures") != nullptr);
        CHECK(find(frame, "Save scene") == nullptr);
    }

    TEST_CASE("menu - once a menu is open, the pointer on another title opens that one instead") {
        kit_test::kit_test_frame frame;
        main_menu menus;
        const std::function<void()> body = [&] {
            menus.draw();
        };
        open_file_menu(frame, body);
        CHECK(find(frame, "Save scene") != nullptr);
        frame.set_mouse(centre_of(frame, "Edit"), false);
        frames(frame, body, 3);
        const ImGuiWindow *popup = shown_window(MENU_WINDOW);
        REQUIRE(popup != nullptr);
        CHECK(find(frame, "Save scene") == nullptr);
        CHECK(find(frame, "Code ligatures") != nullptr);
        const record_item *edit = find(frame, "Edit");
        REQUIRE(edit != nullptr);
        CHECK(popup->Pos.x == edit->bounds.min.x);

        // Without an open menu the pointer alone opens nothing.
        click(frame, AWAY, body);
        CHECK(shown_window(MENU_WINDOW) == nullptr);
        frame.set_mouse(centre_of(frame, "File"), false);
        frames(frame, body, 3);
        CHECK(shown_window(MENU_WINDOW) == nullptr);
    }

    TEST_CASE("menu - a click outside closes the open menu without choosing anything") {
        kit_test::kit_test_frame frame;
        main_menu menus;
        const std::function<void()> body = [&] {
            menus.draw();
        };
        open_file_menu(frame, body);
        click(frame, AWAY, body);
        CHECK(shown_window(MENU_WINDOW) == nullptr);
        CHECK_FALSE(menus.saved);
        CHECK_FALSE(menus.quit);
    }

    TEST_CASE("menu_item - a click presses it once and closes the menu, hovered and held taking the ghost steps") {
        kit_test::kit_test_frame frame;
        main_menu menus;
        const std::function<void()> body = [&] {
            menus.draw();
        };
        open_file_menu(frame, body);
        const math::vec2 at = centre_of(frame, "Save scene");
        frame.set_mouse(at, false);
        frames(frame, body, 2);
        const record_item *hovered = find(frame, "Save scene");
        REQUIRE(hovered != nullptr);
        CHECK(hovered->has(item_state_flags::HOVERED));
        CHECK(hovered->fill == colour_token::GHOST_HOVERED);
        CHECK(hovered->text == colour_token::BODY_TEXT);
        frame.set_mouse(at, true);
        frames(frame, body);
        const record_item *held = find(frame, "Save scene");
        REQUIRE(held != nullptr);
        CHECK(held->has(item_state_flags::HELD));
        CHECK(held->fill == colour_token::GHOST_HELD);
        CHECK_FALSE(menus.saved);
        frame.set_mouse(at, false);
        frames(frame, body);
        CHECK(menus.saved);
        frames(frame, body);
        CHECK(shown_window(MENU_WINDOW) == nullptr);
    }

    TEST_CASE("menu_item - the button going down on a title and up on an item chooses the item") {
        kit_test::kit_test_frame frame;
        main_menu menus;
        const std::function<void()> body = [&] {
            menus.draw();
        };
        frames(frame, body, 2);
        const math::vec2 title = centre_of(frame, "File");
        frame.set_mouse(title, false);
        frames(frame, body);
        frame.set_mouse(title, true);
        frames(frame, body, 3);
        REQUIRE(shown_window(MENU_WINDOW) != nullptr);
        const math::vec2 item = centre_of(frame, "Save scene");
        frame.set_mouse(item, true);
        frames(frame, body, 2);
        CHECK_FALSE(menus.saved);
        frame.set_mouse(item, false);
        frames(frame, body);
        CHECK(menus.saved);
    }

    TEST_CASE("menu_item - a disabled item takes no hover and never presses, by click or by id, and the menu stays") {
        kit_test::kit_test_frame frame;
        main_menu menus;
        const std::function<void()> body = [&] {
            menus.draw();
        };
        open_file_menu(frame, body);
        const record_item *locked = find(frame, "Locked");
        REQUIRE(locked != nullptr);
        CHECK(locked->has(item_state_flags::DISABLED));
        CHECK(locked->text == colour_token::DISABLED_TEXT);
        CHECK(locked->fill == colour_token::CLEAR);
        const u32 id = locked->id;
        click(frame, locked->bounds.centre(), body);
        const record_item *after = find(frame, "Locked");
        REQUIRE(after != nullptr);
        CHECK_FALSE(after->has(item_state_flags::HOVERED));
        CHECK(after->fill == colour_token::CLEAR);
        CHECK_FALSE(menus.locked);
        CHECK(shown_window(MENU_WINDOW) != nullptr);
        // An activation by id presses a disabled ImGui MenuItem; never the kit's.
        ImGui::ActivateItemByID(id);
        frames(frame, body, 2);
        CHECK_FALSE(menus.locked);
        CHECK(shown_window(MENU_WINDOW) != nullptr);
    }

    TEST_CASE("menu_item - the error tone, the shortcut's hint, a check and an icon in the menu's shared columns") {
        kit_test::kit_test_frame frame;
        load_fonts(frame);
        const text_metrics &metrics = frame.kit().metrics();
        const token_set &tokens = frame.kit().tokens();
        main_menu menus;
        const std::function<void()> body = [&] {
            menus.draw();
        };
        open_file_menu(frame, body);
        const record_item *quit = find(frame, "Quit");
        REQUIRE(quit != nullptr);
        CHECK(quit->text == colour_token::ERR);
        frame.set_mouse(quit->bounds.centre(), false);
        frames(frame, body, 2);
        quit = find(frame, "Quit");
        REQUIRE(quit != nullptr);
        CHECK(quit->fill == colour_token::ALERT_HOVERED);
        CHECK(quit->text == colour_token::ERR);

        // The shortcut: faint at rest, right-aligned in the row, muted on the hovered fill.
        frame.set_mouse(AWAY, false);
        frames(frame, body);
        const ImGuiWindow *popup = shown_window(MENU_WINDOW);
        REQUIRE(popup != nullptr);
        const record_item *save = find(frame, "Save scene");
        REQUIRE(save != nullptr);
        const f32 shortcutWidth = metrics.measure(type_role::CONTROL, "Ctrl+S").x;
        const menu_row_parts parts = arrange_menu_row(save->bounds, shortcutWidth, {.mark = true}, tokens);
        CHECK(vertices_in(*popup->DrawList, tokens.colour(colour_token::FAINT), parts.shortcut) > 0);
        CHECK(vertices_in(*popup->DrawList, tokens.colour(colour_token::FAINT), parts.label) == 0);
        frame.set_mouse(save->bounds.centre(), false);
        frames(frame, body, 2);
        CHECK(vertices_in(*popup->DrawList, tokens.colour(colour_token::FAINT), parts.shortcut) == 0);
        CHECK(vertices_in(*popup->DrawList, tokens.colour(colour_token::MUTED), parts.shortcut) > 0);

        // The Edit menu: the checked item draws a tick in its mark column; the item with an icon gives every row the
        // icon column, so both rows lay out alike.
        frame.set_mouse(centre_of(frame, "Edit"), false);
        frames(frame, body, 4);
        frame.set_mouse(AWAY, false);
        frames(frame, body);
        popup = shown_window(MENU_WINDOW);
        REQUIRE(popup != nullptr);
        const record_item *ligatures = find(frame, "Code ligatures");
        const record_item *undo = find(frame, "Undo");
        REQUIRE(ligatures != nullptr);
        REQUIRE(undo != nullptr);
        CHECK(ligatures->bounds.width() == undo->bounds.width());
        const menu_columns shared = {.icon = true, .mark = true};
        const f32 label = metrics.measure(type_role::CONTROL, "Code ligatures").x;
        CHECK(ligatures->bounds.width() == std::ceil(menu_row_width(label, 0.0f, shared, tokens)));
        const menu_row_parts checkedParts = arrange_menu_row(ligatures->bounds, 0.0f, shared, tokens);
        const menu_row_parts undoParts = arrange_menu_row(undo->bounds, 0.0f, shared, tokens);
        const theme_colour text = tokens.colour(colour_token::BODY_TEXT);
        CHECK(vertices_in(*popup->DrawList, text, checkedParts.mark) > 0);
        CHECK(vertices_in(*popup->DrawList, text, undoParts.mark) == 0);
        CHECK(vertices_in(*popup->DrawList, text, undoParts.icon) > 0);
        CHECK(vertices_in(*popup->DrawList, text, checkedParts.icon) == 0);
    }

    TEST_CASE("menu_item - a detail in the shortcut's column: muted at rest and hovered, never faint, dims disabled") {
        // The v8 images: Recent projects' folders were shortcut hints, faint at 3.27 to 3.81:1, though the folder is
        // what tells two projects apart. A detail is drawn where a shortcut would be, in the detail's colour always.
        kit_test::kit_test_frame frame;
        load_fonts(frame);
        const text_metrics &metrics = frame.kit().metrics();
        const token_set &tokens = frame.kit().tokens();
        const std::function<void()> body = [&] {
            const menu_bar bar;
            if (!bar.open()) {
                return;
            }
            if (const menu file("File", {.label = "File"}); file.open()) {
                (void) menu_item("Grid", {.label = "Grid", .detail = "A:/games/grid"});
                (void) menu_item("Rocks", {.label = "Rocks", .detail = "A:/games/rocks", .enabled = false});
                (void) menu_item("Wipe", {.label = "Wipe", .detail = "every save", .emphasis = tone::ERR});
            }
        };
        open_file_menu(frame, body);
        frame.set_mouse(AWAY, false);
        frames(frame, body);
        const ImGuiWindow *popup = shown_window(MENU_WINDOW);
        REQUIRE(popup != nullptr);
        const theme_colour faint = tokens.colour(colour_token::FAINT);
        const theme_colour muted = tokens.colour(colour_token::MUTED);
        REQUIRE(faint != muted);

        // Measured and placed as a shortcut: right-aligned in the row, its text recorded after the label.
        const f32 detailWidth = metrics.measure(type_role::CONTROL, "A:/games/grid").x;
        const f32 labelWidth = metrics.measure(type_role::CONTROL, "Grid").x;
        CHECK(measure(menu_item_props{.label = "Grid", .detail = "A:/games/grid"}, metrics, tokens).x ==
              doctest::Approx(menu_row_width(labelWidth, detailWidth, {}, tokens)));
        const record_item *grid = find(frame, "Grid");
        REQUIRE(grid != nullptr);
        CHECK(text_of(frame, "Grid") == "Grid A:/games/grid");
        const menu_row_parts parts = arrange_menu_row(grid->bounds, detailWidth, {}, tokens);
        CHECK(vertices_in(*popup->DrawList, muted, parts.shortcut) > 0);
        CHECK(vertices_in(*popup->DrawList, faint, parts.shortcut) == 0);
        CHECK(vertices_in(*popup->DrawList, muted, parts.label) == 0);

        // Under the pointer it keeps the detail's colour on the hovered fill.
        frame.set_mouse(grid->bounds.centre(), false);
        frames(frame, body, 2);
        grid = find(frame, "Grid");
        REQUIRE(grid != nullptr);
        CHECK(grid->fill == colour_token::GHOST_HOVERED);
        CHECK(vertices_in(*popup->DrawList, muted, parts.shortcut) > 0);
        CHECK(vertices_in(*popup->DrawList, faint, parts.shortcut) == 0);

        // Disabled, it dims with the label; in the error tone it takes the tone's text.
        const record_item *rocks = find(frame, "Rocks");
        const record_item *wipe = find(frame, "Wipe");
        REQUIRE(rocks != nullptr);
        REQUIRE(wipe != nullptr);
        const f32 rocksWidth = metrics.measure(type_role::CONTROL, "A:/games/rocks").x;
        const menu_row_parts rocksParts = arrange_menu_row(rocks->bounds, rocksWidth, {}, tokens);
        CHECK(vertices_in(*popup->DrawList, tokens.colour(colour_token::DISABLED_TEXT), rocksParts.shortcut) > 0);
        CHECK(vertices_in(*popup->DrawList, muted, rocksParts.shortcut) == 0);
        const f32 wipeWidth = metrics.measure(type_role::CONTROL, "every save").x;
        const menu_row_parts wipeParts = arrange_menu_row(wipe->bounds, wipeWidth, {}, tokens);
        CHECK(vertices_in(*popup->DrawList, tokens.colour(colour_token::ERR), wipeParts.shortcut) > 0);
        CHECK(vertices_in(*popup->DrawList, faint, wipeParts.shortcut) == 0);
    }

    TEST_CASE("menu_item - a shortcut and a detail together assert, and the shortcut shows") {
        kit_test::kit_test_frame frame;
        const fixed_text_metrics metrics;
        const token_set &tokens = frame.kit().tokens();
        const menu_item_props both = {.label = "Save", .shortcut = "Ctrl+S", .detail = "a long detail"};
        const menu_item_props shortcutOnly = {.label = "Save", .shortcut = "Ctrl+S"};
        // measure() takes the shortcut, the one shown.
        CHECK(measure(both, metrics, tokens).x == doctest::Approx(measure(shortcutOnly, metrics, tokens).x));
        (void) frame.frame([&] {
            CONJURE_CHECK_ASSERTS((void) menu_item("Save", both));
        });
        CHECK(frame.kit().record().text_of(*frame.kit().record().find("Save")) == "Save Ctrl+S");
    }

    TEST_CASE("menu_separator - a POPUP_LINE rule across the rows with space above and below") {
        kit_test::kit_test_frame frame;
        const token_set &tokens = frame.kit().tokens();
        main_menu menus;
        const std::function<void()> body = [&] {
            menus.draw();
        };
        open_file_menu(frame, body);
        const ImGuiWindow *popup = shown_window(MENU_WINDOW);
        REQUIRE(popup != nullptr);
        const record_item *save = find(frame, "Save scene");
        const record_item *recent = find(frame, "Recent projects");
        REQUIRE(save != nullptr);
        REQUIRE(recent != nullptr);
        CHECK(frame.kit().record().count(widget_kind::SEPARATOR) == 1);
        const record_item *rule = nullptr;
        for (const record_item &item : frame.kit().record().items()) {
            if (item.kind == widget_kind::SEPARATOR) {
                rule = &item;
            }
        }
        REQUIRE(rule != nullptr);
        const f32 space = popup_px(MENU_SEPARATOR_SPACE, tokens);
        CHECK(rule->bounds.height() == space * 2.0f + 1.0f);
        CHECK(rule->bounds.min.y == save->bounds.max.y);
        CHECK(recent->bounds.min.y == rule->bounds.max.y);
        CHECK(rule->bounds.width() == save->bounds.width());
        const f32 top = rule->bounds.min.y + space;
        const rect line{math::vec2(rule->bounds.min.x, top), math::vec2(rule->bounds.max.x, top + 1.0f)};
        CHECK(rule->fill == colour_token::POPUP_LINE);
        CHECK(vertices_in(*popup->DrawList, tokens.colour(colour_token::POPUP_LINE), line) >= 4);
    }

    TEST_CASE("menu - a submenu opens beside its row when the pointer rests on it, and its item closes every menu") {
        kit_test::kit_test_frame frame;
        main_menu menus;
        const std::function<void()> body = [&] {
            menus.draw();
        };
        open_file_menu(frame, body);
        const ImGuiWindow *parent = shown_window(MENU_WINDOW);
        REQUIRE(parent != nullptr);
        CHECK(shown_window(SUBMENU_WINDOW) == nullptr);
        CHECK(text_of(frame, "Recent projects") == "Recent projects");
        frame.set_mouse(centre_of(frame, "Recent projects"), false);
        frames(frame, body, 3);
        const ImGuiWindow *submenu = shown_window(SUBMENU_WINDOW);
        REQUIRE(submenu != nullptr);
        // Beside the parent, overlapping it by the padding, its first row level with the submenu's row.
        const f32 padding = popup_px(POPUP_PADDING, frame.kit().tokens());
        CHECK(submenu->Pos.x == doctest::Approx(parent->Pos.x + parent->Size.x - padding));
        const record_item *alpha = find(frame, "Alpha");
        const record_item *recent = find(frame, "Recent projects");
        REQUIRE(alpha != nullptr);
        REQUIRE(recent != nullptr);
        CHECK(alpha->bounds.min.y == recent->bounds.min.y);
        CHECK(recent->fill == colour_token::GHOST_HOVERED);
        // A row that opens a submenu is a MENU, as a bar's title is; an item is a MENU_ITEM.
        CHECK(recent->kind == widget_kind::MENU);
        CHECK(alpha->kind == widget_kind::MENU_ITEM);
        // The submenu's chevron: chevron.down turned to point right, in muted, inside the row's mark column.
        const token_set &tokens = frame.kit().tokens();
        const menu_row_parts parts = arrange_menu_row(recent->bounds, 0.0f, {.mark = true}, tokens);
        const rect chevron = kit_test::vertex_bounds(*parent->DrawList, tokens.colour(colour_token::MUTED));
        CHECK(chevron.min.x >= parts.mark.min.x);
        CHECK(chevron.max.x <= parts.mark.max.x);
        CHECK(chevron.height() > chevron.width());

        click(frame, alpha->bounds.centre(), body);
        CHECK(menus.picked);
        frames(frame, body);
        CHECK(shown_window(SUBMENU_WINDOW) == nullptr);
        CHECK(shown_window(MENU_WINDOW) == nullptr);
    }

    TEST_CASE("menu - a split row uses its name directly and opens actions only from the arrow or Right") {
        kit_test::kit_test_frame frame;
        enable_keyboard();
        bool chosen = false;
        bool action = false;
        const std::function<void()> body = [&] {
            const menu_bar bar;
            if (!bar.open()) {
                return;
            }
            if (const menu file("File", {.label = "File"}); file.open()) {
                const menu row("Coding", {.label = "Coding", .split = true});
                chosen = chosen || row.chosen();
                if (row.open()) {
                    action = menu_item("Rename", {.label = "Rename..."}) || action;
                }
            }
        };
        SUBCASE("name and arrow light separately") {
            open_file_menu(frame, body);
            REQUIRE(find(frame, "Coding") != nullptr);
            const rect bounds = find(frame, "Coding")->bounds;
            const math::vec2 name(bounds.min.x + 8.0f, bounds.centre().y);
            const math::vec2 arrow(bounds.max.x - 8.0f, name.y);
            rect left = bounds;
            left.max.x = bounds.min.x + 10.0f;
            rect right = bounds;
            right.min.x = bounds.max.x - 10.0f;
            const theme_colour fill = frame.kit().tokens().colour(colour_token::GHOST_HOVERED);
            frame.set_mouse(name, false);
            frames(frame, body, 3);
            const ImGuiWindow *popup = shown_window(MENU_WINDOW);
            REQUIRE(popup != nullptr);
            CHECK(vertices_in(*popup->DrawList, fill, left) > 0);
            CHECK(vertices_in(*popup->DrawList, fill, right) == 0);
            CHECK(find(frame, "Rename") == nullptr);
            SUBCASE("click name") {
                click(frame, name, body);
                CHECK(chosen);
                CHECK_FALSE(action);
                frames(frame, body);
                CHECK(shown_window(MENU_WINDOW) == nullptr);
            }
            SUBCASE("click arrow") {
                click(frame, arrow, body);
                frames(frame, body, 2);
                CHECK_FALSE(chosen);
                CHECK(vertices_in(*popup->DrawList, fill, left) == 0);
                CHECK(vertices_in(*popup->DrawList, fill, right) > 0);
                REQUIRE(find(frame, "Rename") != nullptr);
                click(frame, centre_of(frame, "Rename"), body);
                CHECK(action);
                CHECK_FALSE(chosen);
            }
        }
        SUBCASE("Enter chooses the name and Right reaches the actions") {
            frames(frame, body, 2);
            ImGui::ActivateItemByID(title_id("File"));
            frames(frame, body, 3);
            REQUIRE(find(frame, "Coding") != nullptr);
            REQUIRE(ImGui::GetCurrentContext()->NavId == find(frame, "Coding")->id);
            press(frame, ImGuiKey_RightArrow, body);
            frames(frame, body);
            CHECK_FALSE(chosen);
            REQUIRE(find(frame, "Rename") != nullptr);
            press(frame, ImGuiKey_LeftArrow, body);
            frames(frame, body);
            press(frame, ImGuiKey_Enter, body);
            CHECK(chosen);
            CHECK_FALSE(action);
        }
    }

    TEST_CASE("menu - keyboard: Down moves between items past a disabled one, Right opens a submenu, Left closes it") {
        kit_test::kit_test_frame frame;
        enable_keyboard();
        main_menu menus;
        const std::function<void()> body = [&] {
            menus.draw();
        };
        frames(frame, body, 2);
        ImGui::ActivateItemByID(title_id("File"));
        frames(frame, body, 3);
        REQUIRE(shown_window(MENU_WINDOW) != nullptr);
        const ImGuiContext &context = *ImGui::GetCurrentContext();
        const u32 save = find(frame, "Save scene")->id;
        const u32 recent = find(frame, "Recent projects")->id;
        const u32 quit = find(frame, "Quit")->id;
        // The menu took the focus on its first item.
        CHECK(context.NavId == save);
        press(frame, ImGuiKey_DownArrow, body);
        CHECK(context.NavId == recent);
        CHECK(find(frame, "Recent projects")->fill == colour_token::GHOST_HOVERED);
        press(frame, ImGuiKey_RightArrow, body);
        frames(frame, body);
        REQUIRE(shown_window(SUBMENU_WINDOW) != nullptr);
        CHECK(context.NavId == find(frame, "Alpha")->id);
        press(frame, ImGuiKey_LeftArrow, body);
        frames(frame, body);
        CHECK(shown_window(SUBMENU_WINDOW) == nullptr);
        REQUIRE(shown_window(MENU_WINDOW) != nullptr);
        CHECK(context.NavId == recent);
        // Down past the disabled item to the item in the error tone, and Enter presses it.
        press(frame, ImGuiKey_DownArrow, body);
        CHECK(context.NavId == quit);
        CHECK_FALSE(menus.locked);
        press(frame, ImGuiKey_Enter, body);
        CHECK(menus.quit);
        frames(frame, body);
        CHECK(shown_window(MENU_WINDOW) == nullptr);
    }

    TEST_CASE("menu - the aim triangle keeps a submenu open while the pointer moves towards it over other rows") {
        kit_test::kit_test_frame frame;
        main_menu menus;
        const std::function<void()> body = [&] {
            menus.draw();
        };
        open_file_menu(frame, body);
        const record_item *recent = find(frame, "Recent projects");
        REQUIRE(recent != nullptr);
        const rect row = recent->bounds;
        frame.set_mouse(row.centre(), false);
        frames(frame, body, 3);
        REQUIRE(shown_window(SUBMENU_WINDOW) != nullptr);
        // Down and right, onto the disabled row below, towards the submenu: it stays.
        frame.set_mouse(math::vec2(row.max.x - 5.0f, row.max.y + 5.0f), false);
        frames(frame, body);
        CHECK(shown_window(SUBMENU_WINDOW) != nullptr);
        // Back to the row, then down and left, away from it: it closes.
        frame.set_mouse(row.centre(), false);
        frames(frame, body, 2);
        REQUIRE(shown_window(SUBMENU_WINDOW) != nullptr);
        frame.set_mouse(math::vec2(row.min.x + 5.0f, row.max.y + 5.0f), false);
        frames(frame, body, 2);
        CHECK(shown_window(SUBMENU_WINDOW) == nullptr);
        CHECK(shown_window(MENU_WINDOW) != nullptr);
    }

    TEST_CASE("menu - keyboard: Right on an item that opens nothing moves to the next title, which Down opens") {
        kit_test::kit_test_frame frame;
        enable_keyboard();
        main_menu menus;
        const std::function<void()> body = [&] {
            menus.draw();
        };
        frames(frame, body, 2);
        ImGui::ActivateItemByID(title_id("File"));
        frames(frame, body, 3);
        REQUIRE(find(frame, "Save scene") != nullptr);
        REQUIRE(ImGui::GetCurrentContext()->NavId == find(frame, "Save scene")->id);
        // As ImGui's own menus: the open menu closes and the keyboard goes to the next title, lit as hovered.
        const ImGuiContext &context = *ImGui::GetCurrentContext();
        press(frame, ImGuiKey_RightArrow, body);
        frames(frame, body, 2);
        CHECK(shown_window(MENU_WINDOW) == nullptr);
        CHECK(context.NavId == title_id("Edit"));
        CHECK(find(frame, "Edit")->fill == colour_token::GHOST_HOVERED);
        press(frame, ImGuiKey_DownArrow, body);
        frames(frame, body, 2);
        REQUIRE(shown_window(MENU_WINDOW) != nullptr);
        CHECK(find(frame, "Code ligatures") != nullptr);
        CHECK(find(frame, "Save scene") == nullptr);
        press(frame, ImGuiKey_LeftArrow, body);
        frames(frame, body, 2);
        CHECK(context.NavId == title_id("File"));
    }

    TEST_CASE("menu - the kit draws the popup: its surface, its edge and a shade shadow, never ImGui's popup fill") {
        kit_test::kit_test_frame frame;
        const token_set &tokens = frame.kit().tokens();
        main_menu menus;
        const std::function<void()> body = [&] {
            menus.draw();
        };
        open_file_menu(frame, body);
        const ImGuiWindow *popup = shown_window(MENU_WINDOW);
        REQUIRE(popup != nullptr);
        const rect area = bounds_of(*popup);
        CHECK(vertices_in(*popup->DrawList, tokens.colour(colour_token::POPUP), area) > 0);
        CHECK(vertices_in(*popup->DrawList, tokens.colour(colour_token::POPUP_LINE), area) > 0);
        // Neither the theme's menu role nor head (the stock popup fill before) is drawn: the popup surface stands
        // apart from the panels behind it (3.16.12).
        CHECK(kit_test::count_vertices(*popup->DrawList, tokens.colour(colour_token::MENU)) == 0);
        CHECK(kit_test::count_vertices(*popup->DrawList, tokens.colour(colour_token::HEAD)) == 0);
        // The shadow reaches below the edge: the shade, black, at a quarter of its opacity a layer.
        const rect below{math::vec2(area.min.x, area.max.y + 1.0f), math::vec2(area.max.x, area.max.y + 12.0f)};
        const theme_colour &shade = tokens.colour(colour_token::SHADE);
        const u32 layer = static_cast<u32>(std::lround(static_cast<f32>(shade.a) / 4.0f));
        const theme_colour line = tokens.colour(colour_token::LINE2);
        usize shadow = 0;
        usize lineShadow = 0;
        for (const ImDrawVert &vertex : popup->DrawList->VtxBuffer) {
            if (!below.contains(math::vec2(vertex.pos.x, vertex.pos.y))) {
                continue;
            }
            const u32 alpha = (vertex.col >> IM_COL32_A_SHIFT) & 0xFFu;
            const ImU32 rgb = vertex.col & IM_COL32(255, 255, 255, 0);
            if (rgb == IM_COL32(shade.r, shade.g, shade.b, 0) && alpha == layer) {
                ++shadow;
            }
            if (rgb == IM_COL32(line.r, line.g, line.b, 0) && alpha < 255) {
                ++lineShadow;
            }
        }
        CHECK(shadow > 0);
        // Never the line2 shadow of before, which greyed High contrast's black around every popup.
        CHECK(lineShadow == 0);
        CHECK((popup->Flags & ImGuiWindowFlags_ChildMenu) != 0);
        CHECK(popup->WindowBorderSize == 0.0f);
    }

    TEST_CASE("popups - every theme: the popup stands apart, its edge and rules show, the shade lightens nothing") {
        // 3.16.12: the popup surface lies MIN_STATE_STEP or more from panel, its edge and a menu's separators as far
        // from both, and the shadow and the modal's dim are the shade, black, so High contrast's black stays black.
        kit_test::kit_test_frame frame;
        main_menu menus;
        dialog_fixture dialog;
        const std::function<void()> body = [&] {
            menus.draw();
            dialog.draw();
        };
        for (const std::string_view name : kit_test::builtin_theme_names()) {
            CAPTURE(name);
            frame.kit().apply_theme(kit_test::builtin(name));
            const token_set &tokens = frame.kit().tokens();
            const theme_colour &panel = tokens.colour(colour_token::PANEL);
            const theme_colour &surface = tokens.colour(colour_token::POPUP);
            const theme_colour &edge = tokens.colour(colour_token::POPUP_LINE);
            CHECK(theme_colour_difference(surface, panel) >= MIN_STATE_STEP);
            CHECK(theme_colour_difference(edge, surface) >= MIN_STATE_STEP);
            CHECK(theme_colour_difference(edge, panel) >= MIN_STATE_STEP);
            open_file_menu(frame, body);
            const ImGuiWindow *popup = shown_window(MENU_WINDOW);
            REQUIRE(popup != nullptr);
            const rect area = bounds_of(*popup);
            CHECK(vertices_in(*popup->DrawList, surface, area) > 0);
            CHECK(vertices_in(*popup->DrawList, edge, area) >= 8);
            const theme_colour &shade = tokens.colour(colour_token::SHADE);
            CHECK(shade.r == 0);
            CHECK(shade.g == 0);
            CHECK(shade.b == 0);
            // Nothing translucent around the popup is lighter than black: no grey halo in any theme.
            for (const ImDrawVert &vertex : popup->DrawList->VtxBuffer) {
                const u32 alpha = (vertex.col >> IM_COL32_A_SHIFT) & 0xFFu;
                if (area.contains(math::vec2(vertex.pos.x, vertex.pos.y)) || alpha == 0 || alpha == 255) {
                    continue;
                }
                CHECK((vertex.col & IM_COL32(255, 255, 255, 0)) == 0u);
            }
            press(frame, ImGuiKey_Escape, body);
            click(frame, AWAY, body);
            frames(frame, body, 2);
        }
        frame.kit().apply_theme(kit_test::builtin("Midnight"));
    }

    TEST_CASE("menu - Escape closes the open menu without a choice") {
        kit_test::kit_test_frame frame;
        enable_keyboard();
        main_menu menus;
        const std::function<void()> body = [&] {
            menus.draw();
        };
        open_file_menu(frame, body);
        press(frame, ImGuiKey_Escape, body);
        frames(frame, body);
        CHECK(shown_window(MENU_WINDOW) == nullptr);
        CHECK_FALSE(menus.saved);
        CHECK_FALSE(menus.quit);
    }

    TEST_CASE("menu - a disabled menu never opens, and an open menu that becomes disabled closes") {
        kit_test::kit_test_frame frame;
        main_menu menus;
        const std::function<void()> body = [&] {
            menus.draw();
        };
        open_file_menu(frame, body);
        menus.fileEnabled = false;
        frames(frame, body, 2);
        CHECK(shown_window(MENU_WINDOW) == nullptr);
        const record_item *file = find(frame, "File");
        REQUIRE(file != nullptr);
        CHECK(file->has(item_state_flags::DISABLED));
        CHECK(file->text == colour_token::DISABLED_TEXT);
        CHECK(file->fill == colour_token::CLEAR);
        click(frame, file->bounds.centre(), body);
        CHECK(shown_window(MENU_WINDOW) == nullptr);
        ImGui::ActivateItemByID(title_id("File"));
        frames(frame, body, 3);
        CHECK(shown_window(MENU_WINDOW) == nullptr);
    }

    TEST_CASE("menu - a menu submitted twice in a frame appends to the first, with one title") {
        kit_test::kit_test_frame frame;
        load_fonts(frame);
        bool first = false;
        bool second = false;
        const std::function<void()> body = [&] {
            const menu_bar bar;
            if (!bar.open()) {
                return;
            }
            if (const menu file("File", {.label = "File"}); file.open()) {
                first = menu_item("One", {.label = "One"}) || first;
            }
            if (const menu again("File", {.label = "File"}); again.open()) {
                second = menu_item("Two", {.label = "Two"}) || second;
            }
        };
        open_file_menu(frame, body);
        CHECK(all_of(frame, "File").size() == 1);
        const record_item *one = find(frame, "One");
        const record_item *two = find(frame, "Two");
        REQUIRE(one != nullptr);
        REQUIRE(two != nullptr);
        CHECK(two->bounds.min.y == one->bounds.max.y);
        // The second submission paints no chrome over the first one's rows: One's label lies over the menu fill.
        const ImGuiWindow *popup = shown_window(MENU_WINDOW);
        REQUIRE(popup != nullptr);
        const token_set &tokens = frame.kit().tokens();
        const ImU32 fill = packed_colour(tokens.colour(colour_token::POPUP));
        const ImU32 text = packed_colour(tokens.colour(colour_token::BODY_TEXT));
        const int label = first_vertex_in(*popup->DrawList, text, one->bounds);
        REQUIRE(label >= 0);
        CHECK(label > last_vertex_in(*popup->DrawList, fill, bounds_of(*popup)));
        click(frame, two->bounds.centre(), body);
        CHECK(second);
        CHECK_FALSE(first);
    }

    TEST_CASE("menu_item - outside a popup it is a row of its own width at the cursor, its states previewable") {
        kit_test::kit_test_frame frame;
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        const menu_item_props props = {.label = "Save scene", .shortcut = "Ctrl+S"};
        i32 presses = 0;
        const std::function<void()> body = [&] {
            presses += menu_item("plain", props) ? 1 : 0;
            const state_preview_scope look(item_state_flags::HOVERED);
            (void) menu_item("previewed", props);
        };
        frames(frame, body, 2);
        const record_item *plain = find(frame, "plain");
        const record_item *previewed = find(frame, "previewed");
        REQUIRE(plain != nullptr);
        REQUIRE(previewed != nullptr);
        // The kit test window has no padding: at the cursor, as wide as the line, and the next one below it.
        CHECK(plain->bounds.min == math::vec2(0.0f, 0.0f));
        CHECK(plain->bounds.width() == 800.0f);
        CHECK(plain->bounds.width() >= measure(props, metrics, frame.kit().tokens()).x);
        CHECK(previewed->bounds.min.y == plain->bounds.max.y);
        CHECK(plain->fill == colour_token::CLEAR);
        CHECK(previewed->fill == colour_token::GHOST_HOVERED);
        CHECK_FALSE(previewed->has(item_state_flags::HOVERED));
        click(frame, plain->bounds.centre(), body);
        CHECK(presses == 1);
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("menu_item - grouped choices expand in place, indent, and stay keyboard accessible") {
        kit_test::kit_test_frame frame;
        enable_keyboard();
        bool expanded = false;
        bool picked = false;
        const std::function<void()> body = [&] {
            const menu_bar bar;
            if (!bar.open()) {
                return;
            }
            const menu file("File", {.label = "File"});
            if (!file.open()) {
                return;
            }
            if (menu_item("Group", {.label = "Group", .expanded = expanded})) {
                expanded = !expanded;
            }
            if (expanded && menu_item("Child", {.label = "Child", .nested = true})) {
                picked = true;
            }
        };
        frames(frame, body, 2);
        ImGui::ActivateItemByID(title_id("File"));
        frames(frame, body, 3);
        REQUIRE(find(frame, "Group") != nullptr);
        CHECK(find(frame, "Group")->role == type_role::HEADING);
        // The first arrow gives the opened menu the keyboard, on its first row.
        press(frame, ImGuiKey_DownArrow, body);
        REQUIRE(ImGui::GetCurrentContext()->NavId == find(frame, "Group")->id);
        press(frame, ImGuiKey_RightArrow, body);
        REQUIRE(expanded);
        REQUIRE(find(frame, "Child") != nullptr);
        const auto &tokens = frame.kit().tokens();
        const auto &metrics = frame.kit().metrics();
        const auto plain = measure(menu_item_props{.label = "Child"}, metrics, tokens);
        const auto child = measure(menu_item_props{.label = "Child", .nested = true}, metrics, tokens);
        CHECK(child.x - plain.x == doctest::Approx(32.0f));
        press(frame, ImGuiKey_LeftArrow, body);
        REQUIRE_FALSE(expanded);
        REQUIRE(shown_window(MENU_WINDOW) != nullptr);
        press(frame, ImGuiKey_Enter, body);
        REQUIRE(expanded);
        press(frame, ImGuiKey_DownArrow, body);
        REQUIRE(ImGui::GetCurrentContext()->NavId == find(frame, "Child")->id);
        press(frame, ImGuiKey_Enter, body);
        CHECK(picked);
        CHECK(shown_window(MENU_WINDOW) == nullptr);
    }

    TEST_CASE("menu_item - a nested row has its icon in the indent, and opening its group moves no heading") {
        kit_test::kit_test_frame frame;
        load_fonts(frame);
        const text_metrics &metrics = frame.kit().metrics();
        bool expanded = false;
        const std::function<void()> body = [&] {
            const menu_bar bar;
            if (!bar.open()) {
                return;
            }
            const menu file("File", {.label = "File"});
            if (!file.open()) {
                return;
            }
            (void) menu_item("Group", {.label = "Group", .expanded = expanded});
            if (expanded) {
                (void) menu_item("Child", {.label = "Child", .icon = "entity.scene", .nested = true});
            }
        };
        const auto &tokens = frame.kit().tokens();
        const auto left = [&](std::string_view key, colour_token colour) {
            const auto &window = CONJURE_REQUIRE_NOT_NULL(shown_window(MENU_WINDOW));
            const auto &row = CONJURE_REQUIRE_NOT_NULL(find(frame, key));
            const auto ink = bounds_in(*window.DrawList, packed_colour(tokens.colour(colour)), row.bounds);
            REQUIRE(ink.has_value());
            return ink->min.x;
        };
        frames(frame, body, 2);
        ImGui::ActivateItemByID(title_id("File"));
        frames(frame, body, 3);
        const f32 heading = left("Group", colour_token::STRONG);
        expanded = true;
        frames(frame, body, 3);
        CHECK(left("Group", colour_token::STRONG) == heading);
        // The icon begins about where the heading's letters do, well before the child's own.
        const f32 icon = left("Child", colour_token::BODY_TEXT);
        CHECK(icon >= heading - 2.0f);
        CHECK(icon <= heading + 4.0f);
        const auto plain = measure(menu_item_props{.label = "Child", .nested = true}, metrics, tokens);
        const auto pictured = measure(
          menu_item_props{.label = "Child", .icon = "entity.scene", .nested = true}, metrics, tokens
        );
        CHECK(pictured.x == plain.x);
    }

    TEST_CASE("menu_item - with ImGuiItemFlags_AutoClosePopups off a press leaves the menu open") {
        kit_test::kit_test_frame frame;
        i32 presses = 0;
        const std::function<void()> body = [&] {
            const menu_bar bar;
            if (!bar.open()) {
                return;
            }
            if (const menu file("File", {.label = "File"}); file.open()) {
                ImGui::PushItemFlag(ImGuiItemFlags_AutoClosePopups, false);
                presses += menu_item("Stay", {.label = "Stay"}) ? 1 : 0;
                ImGui::PopItemFlag();
            }
        };
        open_file_menu(frame, body);
        click(frame, centre_of(frame, "Stay"), body);
        CHECK(presses == 1);
        CHECK(shown_window(MENU_WINDOW) != nullptr);
    }

    TEST_CASE("menu - a menu or menu item without a key asserts and submits nothing") {
        kit_test::kit_test_frame frame;
        (void) frame.frame([] {
            CONJURE_CHECK_ASSERTS(CHECK_FALSE(menu_item({}, {.label = "Nameless"})));
            CONJURE_CHECK_ASSERTS(CHECK_FALSE(menu({}, {.label = "Nameless"}).open()));
        });
        CHECK(frame.kit().record().items().empty());
    }

    /*=======================================================================*/
    // Popup menus and context menus

    TEST_CASE("popup_menu - opens below its opener, at least as wide, and closes on an item's press") {
        kit_test::kit_test_frame frame;
        const rect anchor = rect::at(math::vec2(100.0f, 100.0f), math::vec2(180.0f, 26.0f));
        bool open = false;
        bool chosen = false;
        bool wasOpen = false;
        const std::function<void()> body = [&] {
            if (button("layout", {.label = "Layout", .dropdown = true}, anchor)) {
                open_popup("layout_menu");
            }
            wasOpen = is_popup_open("layout_menu");
            if (const popup_menu menu("layout_menu"); menu.open()) {
                open = true;
                chosen = menu_item("Default", {.label = "Default"}) || chosen;
            } else {
                open = false;
            }
        };
        frames(frame, body, 2);
        CHECK_FALSE(open);
        CHECK_FALSE(wasOpen);
        click(frame, anchor.centre(), body);
        frames(frame, body);
        CHECK(open);
        CHECK(wasOpen);
        const ImGuiWindow *window = popup_window(kit_id("layout_menu"));
        REQUIRE(window != nullptr);
        CHECK(window->Pos.x == anchor.min.x);
        CHECK(window->Pos.y == anchor.max.y);
        CHECK(window->Size.x == anchor.width());
        const record_item *item = find(frame, "Default");
        REQUIRE(item != nullptr);
        CHECK(item->bounds.width() == anchor.width() - 8.0f);
        click(frame, item->bounds.centre(), body);
        CHECK(chosen);
        frames(frame, body);
        CHECK_FALSE(open);
        CHECK_FALSE(wasOpen);
    }

    TEST_CASE("popup_menu - a growing group stays on its opening side and scrolls to keyboard choices") {
        kit_test::kit_test_frame frame(math::vec2(800.0f, 420.0f));
        enable_keyboard();
        const rect anchor = rect::at(math::vec2(100.0f, 270.0f), math::vec2(120.0f, 26.0f));
        bool expanded = false;
        int chosen = -1;
        const std::function<void()> body = [&] {
            if (button("add", {.label = "Add"}, anchor)) {
                open_popup("groups");
            }
            const popup_menu menu("groups", {.anchor = anchor, .keepSide = true});
            if (!menu.open()) {
                return;
            }
            if (menu_item("group", {.label = "Group", .expanded = expanded})) {
                expanded = !expanded;
            }
            if (expanded) {
                for (int index = 0; index < 9; ++index) {
                    const std::string name = std::to_string(index);
                    if (menu_item(name, {.label = name, .nested = true})) {
                        chosen = index;
                    }
                }
            }
        };
        frames(frame, body, 2);
        click(frame, anchor.centre(), body);
        frames(frame, body, 3);
        const auto &window = CONJURE_REQUIRE_NOT_NULL(popup_window(kit_id("groups")));
        REQUIRE(window.Pos.y == anchor.max.y);
        const auto at = CONJURE_REQUIRE_NOT_NULL(find(frame, "group")).bounds.centre();
        click(frame, at, body);
        frames(frame, body, 4);
        REQUIRE(expanded);
        CHECK(window.Pos.y == anchor.max.y);
        CHECK(window.Pos.y + window.Size.y <= 420.0f);
        CHECK(window.ScrollbarY);
        CHECK(window.ScrollMax.y > 0.0f);
        click(frame, at, body);
        REQUIRE_FALSE(expanded);
        press(frame, ImGuiKey_RightArrow, body);
        REQUIRE(expanded);
        for (int index = 0; index < 9; ++index) {
            press(frame, ImGuiKey_DownArrow, body);
        }
        CHECK(window.Scroll.y > 0.0f);
        press(frame, ImGuiKey_Enter, body);
        CHECK(chosen == 8);
    }

    TEST_CASE("popup_menu - above its anchor where there is no room below, and nothing for an empty key") {
        kit_test::kit_test_frame frame(math::vec2(800.0f, 300.0f));
        const rect anchor = rect::at(math::vec2(100.0f, 270.0f), math::vec2(120.0f, 26.0f));
        bool open = false;
        const std::function<void()> body = [&] {
            if (button("bottom", {.label = "Bottom"}, anchor)) {
                open_popup("bottom_menu");
            }
            if (const popup_menu menu("bottom_menu", {.anchor = anchor}); menu.open()) {
                open = true;
                (void) menu_item("First", {.label = "First"});
                (void) menu_item("Second", {.label = "Second"});
            } else {
                open = false;
            }
        };
        frames(frame, body, 2);
        click(frame, anchor.centre(), body);
        frames(frame, body, 2);
        REQUIRE(open);
        const ImGuiWindow *window = popup_window(kit_id("bottom_menu"));
        REQUIRE(window != nullptr);
        CHECK(window->Pos.y + window->Size.y == doctest::Approx(anchor.min.y));
        (void) frame.frame([] {
            open_popup({});
            CHECK_FALSE(is_popup_open({}));
            CHECK(popup_id({}) == 0);
            CHECK_FALSE(popup_menu({}).open());
        });
    }

    TEST_CASE("context_menu - an item's opens on a right click over the item, at the pointer, never on a left click") {
        kit_test::kit_test_frame frame;
        const rect area = rect::at(math::vec2(100.0f, 100.0f), math::vec2(120.0f, 26.0f));
        bool open = false;
        bool renamed = false;
        const std::function<void()> body = [&] {
            (void) button("entity", {.label = "Cell (19)"}, area);
            if (const context_menu menu; menu.open()) {
                open = true;
                renamed = menu_item("Rename", {.label = "Rename"}) || renamed;
            } else {
                open = false;
            }
        };
        frames(frame, body, 2);
        click(frame, area.centre(), body);
        CHECK_FALSE(open);
        right_click(frame, area.centre(), body);
        frames(frame, body);
        REQUIRE(open);
        const record_item *entity = find(frame, "entity");
        REQUIRE(entity != nullptr);
        const ImGuiWindow *window = popup_window(entity->id);
        REQUIRE(window != nullptr);
        // ImGui opens it a pixel right of the pointer, so a right click without moving can open another one.
        CHECK(window->Pos.x == area.centre().x + 1.0f);
        CHECK(window->Pos.y == area.centre().y);
        click(frame, centre_of(frame, "Rename"), body);
        CHECK(renamed);
        frames(frame, body);
        CHECK_FALSE(open);
        right_click(frame, math::vec2(500.0f, 400.0f), body);
        frames(frame, body);
        CHECK_FALSE(open);
    }

    TEST_CASE("context_menu - a window's opens on a right click in the window, over an item only when asked") {
        kit_test::kit_test_frame frame;
        const rect area = rect::at(math::vec2(100.0f, 100.0f), math::vec2(120.0f, 26.0f));
        bool overItems = false;
        bool open = false;
        const std::function<void()> body = [&] {
            (void) button("entity", {.label = "Cell (19)"}, area);
            const context_menu_props props = {.target = context_target::WINDOW, .overItems = overItems};
            if (const context_menu menu("background", props); menu.open()) {
                open = true;
                (void) menu_item("Create", {.label = "Create"});
            } else {
                open = false;
            }
        };
        frames(frame, body, 2);
        right_click(frame, area.centre(), body);
        frames(frame, body);
        CHECK_FALSE(open);
        right_click(frame, math::vec2(400.0f, 300.0f), body);
        frames(frame, body);
        CHECK(open);
        click(frame, AWAY, body);
        CHECK_FALSE(open);
        overItems = true;
        right_click(frame, area.centre(), body);
        frames(frame, body);
        CHECK(open);
    }

    TEST_CASE("context_menu - one without a target opens by its key alone, no click opens it") {
        kit_test::kit_test_frame frame(math::vec2(400.0f, 300.0f));
        bool ask = false;
        bool open = false;
        rect item = {};
        const std::function<void()> body = [&] {
            (void) button("target", {.label = "Target"});
            item = frame.kit().record().find("target")->bounds;
            if (ask) {
                open_popup("asked");
                ask = false;
            }
            const context_menu menu("asked", {.target = context_target::NONE});
            open = menu.open();
            if (open) {
                (void) menu_item("Entry", {.label = "Entry"});
            }
        };
        (void) frame.frame(body);
        // Over the item submitted last, and over the window beside it.
        for (const math::vec2 &at : {item.centre(), math::vec2(300.0f, 250.0f)}) {
            frame.set_mouse(at, false);
            (void) frame.frame(body);
            ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Right, true);
            (void) frame.frame(body);
            ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Right, false);
            (void) frame.frame(body);
            (void) frame.frame(body);
            CHECK_FALSE(open);
        }
        ask = true;
        (void) frame.frame(body);
        (void) frame.frame(body);
        CHECK(open);
    }

    TEST_CASE("context_menu - an item's without a key and without an item id before it asserts and opens nothing") {
        kit_test::kit_test_frame frame;
        (void) frame.frame([] {
            label({.text = "No id"});
            CONJURE_CHECK_ASSERTS(CHECK_FALSE(context_menu().open()));
        });
    }

    /*=======================================================================*/
    // Popup lists

    TEST_CASE("popup_list - opens below its opener with one row per entry, in order, the first focused") {
        kit_test::kit_test_frame frame;
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        list_fixture list;
        list.rows = {
            list_row{.text = "Player > Transform > position", .detail = "(1.00, 2.00, 0.00)"},
            list_row{.text = "Player > Sprite"},
            list_row{.text = "Enemy (all children)"},
        };
        const std::function<void()> body = [&] {
            list.draw();
        };
        frames(frame, body, 2);
        CHECK(list_rows(frame).empty());
        click(frame, list.anchor.centre(), body);
        frames(frame, body, 2);
        REQUIRE(list.listOpen);
        const std::vector<record_item> rows = list_rows(frame);
        REQUIRE(rows.size() == 3);
        CHECK(frame.kit().record().text_of(rows[0]) == "Player > Transform > position (1.00, 2.00, 0.00)");
        CHECK(frame.kit().record().text_of(rows[1]) == "Player > Sprite");
        CHECK(frame.kit().record().text_of(rows[2]) == "Enemy (all children)");
        CHECK(rows[0].bounds.max.y == rows[1].bounds.min.y);
        CHECK(rows[0].bounds.height() == 22.0f);
        CHECK(rows[0].kind == widget_kind::LIST_ROW);
        CHECK(rows[0].text == colour_token::BODY_TEXT);
        const ImGuiWindow *window = popup_window(kit_id("pins"));
        REQUIRE(window != nullptr);
        const f32 scrollbar = ImGui::GetStyle().ScrollbarSize;
        const math::vec2 size = popup_list_size(list.rows, {}, list.anchor.width(), scrollbar, metrics,
          frame.kit().tokens());
        CHECK(window->Size.x == size.x);
        CHECK(window->Size.y == size.y);
        CHECK(window->Pos.x == list.anchor.min.x);
        CHECK(window->Pos.y == list.anchor.max.y);
        // The list took the keyboard focus, on its first row.
        CHECK(ImGui::GetCurrentContext()->NavWindow == window);
        CHECK(ImGui::GetCurrentContext()->NavId == rows[0].id);
        CHECK_FALSE(list.chosen.has_value());
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("popup_list - opened inside a toolbar strip, its rows go in the popup, never where the strip would") {
        kit_test::kit_test_frame frame(math::vec2(800.0f, 400.0f));
        const std::array<list_row, 2> rows = {list_row{.text = "One"}, list_row{.text = "Two"}};
        std::optional<usize> chosen = std::nullopt;
        bool menuItem = false;
        bool after = false;
        const std::function<void()> body = [&] {
            toolbar_strip strip("toolbar");
            if (button("pill", {.label = "Persist 2", .emphasis = tone::PERSIST})) {
                open_popup("pins");
            }
            const std::optional<usize> row = popup_list("pins", rows);
            if (row.has_value()) {
                chosen = row;
            }
            if (button("layout", {.label = "Layout", .dropdown = true})) {
                open_popup("layouts");
            }
            if (const popup_menu menu("layouts"); menu.open()) {
                // A widget of the caller's own goes at the popup's cursor, not where the strip would place it.
                label({.text = "Layouts"});
                menuItem = menu_item("Default", {.label = "Default"}) || menuItem;
            }
            // The strip places what follows the popups as it would without them.
            after = button("after", {.label = "After"}) || after;
        };
        frames(frame, body, 2);
        const f32 gap = frame.kit().tokens().px(metric::GAP_TOOLBAR);
        const record_item *pill = find(frame, "pill");
        const record_item *layout = find(frame, "layout");
        const record_item *next = find(frame, "after");
        REQUIRE(pill != nullptr);
        REQUIRE(layout != nullptr);
        REQUIRE(next != nullptr);
        CHECK(layout->bounds.min.x == doctest::Approx(pill->bounds.max.x + gap));
        CHECK(next->bounds.min.x == doctest::Approx(layout->bounds.max.x + gap));

        click(frame, pill->bounds.centre(), body);
        frames(frame, body, 2);
        const ImGuiContext &context = *ImGui::GetCurrentContext();
        REQUIRE(context.OpenPopupStack.Size == 1);
        const ImGuiWindow *list = popup_window(context.OpenPopupStack[0].PopupId);
        REQUIRE(list != nullptr);
        const std::vector<record_item> shown = list_rows(frame);
        REQUIRE(shown.size() == 2);
        CHECK(shown[0].bounds.min.x == list->Pos.x + 4.0f);
        CHECK(shown[0].bounds.min.y == list->Pos.y + 4.0f);
        CHECK(shown[0].bounds.max.x == list->Pos.x + list->Size.x - 4.0f);
        layout = find(frame, "layout");
        next = find(frame, "after");
        REQUIRE(layout != nullptr);
        REQUIRE(next != nullptr);
        CHECK(next->bounds.min.x == doctest::Approx(layout->bounds.max.x + gap));
        click(frame, shown[1].bounds.centre(), body);
        REQUIRE(chosen.has_value());
        CHECK(*chosen == 1);

        click(frame, centre_of(frame, "layout"), body);
        frames(frame, body, 2);
        const record_item *heading = label_with(frame, "Layouts");
        const record_item *item = find(frame, "Default");
        const record_item *opener = find(frame, "layout");
        REQUIRE(heading != nullptr);
        REQUIRE(item != nullptr);
        REQUIRE(opener != nullptr);
        REQUIRE(context.OpenPopupStack.Size == 1);
        const ImGuiWindow *menuWindow = popup_window(context.OpenPopupStack[0].PopupId);
        REQUIRE(menuWindow != nullptr);
        CHECK(heading->bounds.min.x == menuWindow->Pos.x + 4.0f);
        CHECK(heading->bounds.min.y == opener->bounds.max.y + 4.0f);
        CHECK(item->bounds.min.y == heading->bounds.max.y);
        click(frame, item->bounds.centre(), body);
        CHECK(menuItem);
        CHECK_FALSE(after);
    }

    TEST_CASE("popup_list - a click on a row chooses it once and closes the list") {
        kit_test::kit_test_frame frame;
        list_fixture list;
        list.rows = {list_row{.text = "One"}, list_row{.text = "Two"}, list_row{.text = "Three"}};
        const std::function<void()> body = [&] {
            list.draw();
        };
        frames(frame, body, 2);
        click(frame, list.anchor.centre(), body);
        frames(frame, body, 2);
        const std::vector<record_item> rows = list_rows(frame);
        REQUIRE(rows.size() == 3);
        const math::vec2 at = rows[1].bounds.centre();
        frame.set_mouse(at, false);
        frames(frame, body, 2);
        CHECK(list_rows(frame)[1].fill == colour_token::GHOST_HOVERED);
        CHECK(list_rows(frame)[0].fill == colour_token::CLEAR);
        click(frame, at, body);
        REQUIRE(list.chosen.has_value());
        CHECK(*list.chosen == 1);
        CHECK(list.choices == 1);
        frames(frame, body);
        CHECK_FALSE(list.listOpen);
        CHECK(list_rows(frame).empty());
    }

    TEST_CASE("popup_list - Up and Down move the focus, Enter chooses the focused row") {
        kit_test::kit_test_frame frame;
        enable_keyboard();
        list_fixture list;
        list.rows = {list_row{.text = "One"}, list_row{.text = "Two"}, list_row{.text = "Three"}};
        const std::function<void()> body = [&] {
            list.draw();
        };
        frames(frame, body, 2);
        click(frame, list.anchor.centre(), body);
        frames(frame, body, 2);
        const ImGuiContext &context = *ImGui::GetCurrentContext();
        REQUIRE(context.NavId == list_rows(frame)[0].id);
        press(frame, ImGuiKey_DownArrow, body);
        press(frame, ImGuiKey_DownArrow, body);
        CHECK(context.NavId == list_rows(frame)[2].id);
        CHECK(list_rows(frame)[2].fill == colour_token::GHOST_HOVERED);
        press(frame, ImGuiKey_UpArrow, body);
        CHECK(context.NavId == list_rows(frame)[1].id);
        press(frame, ImGuiKey_Enter, body);
        REQUIRE(list.chosen.has_value());
        CHECK(*list.chosen == 1);
        CHECK(list.choices == 1);
        frames(frame, body);
        CHECK_FALSE(list.listOpen);
    }

    TEST_CASE("popup_list - Enter right after a click opened it chooses the focused first row") {
        kit_test::kit_test_frame frame;
        enable_keyboard();
        list_fixture list;
        list.rows = {list_row{.text = "One"}, list_row{.text = "Two"}};
        const std::function<void()> body = [&] {
            list.draw();
        };
        frames(frame, body, 2);
        click(frame, list.anchor.centre(), body);
        frames(frame, body, 2);
        // Opened by the pointer, ImGui's keyboard cursor does not show and its activation ignores Enter.
        CHECK_FALSE(ImGui::GetCurrentContext()->NavCursorVisible);
        press(frame, ImGuiKey_Enter, body);
        REQUIRE(list.chosen.has_value());
        CHECK(*list.chosen == 0);
        CHECK(list.choices == 1);
    }

    TEST_CASE("popup_list - Escape closes it without a choice and gives the focus back to the opener") {
        kit_test::kit_test_frame frame;
        enable_keyboard();
        list_fixture list;
        list.rows = {list_row{.text = "One"}, list_row{.text = "Two"}};
        const std::function<void()> body = [&] {
            list.draw();
        };
        frames(frame, body, 2);
        click(frame, list.anchor.centre(), body);
        frames(frame, body, 2);
        REQUIRE(list.listOpen);
        press(frame, ImGuiKey_DownArrow, body);
        press(frame, ImGuiKey_Escape, body);
        frames(frame, body);
        CHECK_FALSE(list.listOpen);
        CHECK_FALSE(list.chosen.has_value());
        const ImGuiContext &context = *ImGui::GetCurrentContext();
        const record_item *pill = find(frame, "pill");
        REQUIRE(pill != nullptr);
        CHECK(context.NavWindow == ImGui::FindWindowByName("Kit"));
        CHECK(context.NavId == pill->id);
    }

    TEST_CASE("popup_list - the wheel scrolls rows past the visible ones, and only the visible ones are submitted") {
        kit_test::kit_test_frame frame;
        list_fixture list;
        list.rows.assign(1000, list_row{.text = "Row"});
        list.props.visibleRows = 5;
        const std::function<void()> body = [&] {
            list.draw();
        };
        frames(frame, body, 2);
        click(frame, list.anchor.centre(), body);
        frames(frame, body, 2);
        const ImGuiWindow *window = popup_window(kit_id("pins"));
        REQUIRE(window != nullptr);
        CHECK(window->Size.y == 5.0f * 22.0f + 8.0f);
        CHECK(list_rows(frame).size() < 12);
        CHECK(window->Scroll.y == 0.0f);
        frame.set_mouse(math::vec2(window->Pos.x + 20.0f, window->Pos.y + 30.0f), false);
        frames(frame, body);
        ImGui::GetIO().AddMouseWheelEvent(0.0f, -3.0f);
        frames(frame, body, 2);
        CHECK(window->Scroll.y > 0.0f);
        const std::vector<record_item> rows = list_rows(frame);
        REQUIRE_FALSE(rows.empty());
        CHECK(rows.size() < 12);
        CHECK(list.listOpen);
    }

    TEST_CASE("popup_list - a row too long for its width ends in an ellipsis inside the row, its text recorded whole") {
        kit_test::kit_test_frame frame;
        load_fonts(frame);
        list_fixture list;
        const std::string longText(200, 'x');
        list.rows = {list_row{.text = longText, .detail = "(1.00, 2.00, 3.00)"}};
        list.props.maxWidth = 200.0f;
        const std::function<void()> body = [&] {
            list.draw();
        };
        frames(frame, body, 2);
        click(frame, list.anchor.centre(), body);
        frames(frame, body, 2);
        const ImGuiWindow *window = popup_window(kit_id("pins"));
        REQUIRE(window != nullptr);
        CHECK(window->Size.x == 200.0f);
        const std::vector<record_item> rows = list_rows(frame);
        REQUIRE(rows.size() == 1);
        CHECK(frame.kit().record().text_of(rows[0]) == longText + " (1.00, 2.00, 3.00)");
        const theme_colour text = frame.kit().tokens().colour(colour_token::BODY_TEXT);
        const rect row = rows[0].bounds;
        const rect beyond{math::vec2(row.max.x, row.min.y), math::vec2(800.0f, row.max.y)};
        CHECK(vertices_in(*window->DrawList, text, beyond) == 0);
        CHECK(vertices_in(*window->DrawList, text, row) > 0);
    }

    TEST_CASE("popup_list - without rows it says so in one muted line, and a faint note is muted under the pointer") {
        kit_test::kit_test_frame frame;
        load_fonts(frame);
        list_fixture list;
        list.props.empty = "No pins: pin a field with its pin in the Inspector.";
        const std::function<void()> body = [&] {
            list.draw();
        };
        frames(frame, body, 2);
        click(frame, list.anchor.centre(), body);
        frames(frame, body, 2);
        const record_item *empty = label_with(frame, list.props.empty);
        REQUIRE(empty != nullptr);
        CHECK(empty->text == colour_token::MUTED);
        CHECK(list_rows(frame).empty());
        const ImGuiWindow *window = popup_window(kit_id("pins"));
        REQUIRE(window != nullptr);
        CHECK(window->Size.y == 22.0f + 8.0f);
        press(frame, ImGuiKey_Enter, body);
        CHECK_FALSE(list.chosen.has_value());

        // A row whose target is gone: its note is faint at rest and muted on the hovered fill.
        click(frame, AWAY, body);
        list.rows = {list_row{
          .text = "5f1c9a20",
          .detail = "destroyed in play",
          .detailRole = type_role::BODY,
          .detailColour = colour_token::FAINT,
        }};
        click(frame, list.anchor.centre(), body);
        frames(frame, body, 2);
        window = popup_window(kit_id("pins"));
        REQUIRE(window != nullptr);
        const token_set &tokens = frame.kit().tokens();
        const rect row = list_rows(frame)[0].bounds;
        CHECK(vertices_in(*window->DrawList, tokens.colour(colour_token::FAINT), row) > 0);
        frame.set_mouse(row.centre(), false);
        frames(frame, body, 2);
        CHECK(vertices_in(*window->DrawList, tokens.colour(colour_token::FAINT), row) == 0);
        CHECK(vertices_in(*window->DrawList, tokens.colour(colour_token::MUTED), row) > 0);
    }

    /*=======================================================================*/
    // Modal dialogs

    TEST_CASE("prompt_size - binary steps with decimal labels trim only a trailing zero") {
        constexpr u64 MB = 1024 * 1024;
        constexpr u64 GB = 1024 * MB;
        CHECK(prompt_size(201) == "201 B");
        CHECK(prompt_size(1024) == "1 KB");
        CHECK(prompt_size(100 * MB) == "100 MB");
        CHECK(prompt_size(4 * GB) == "4 GB");
        CHECK(prompt_size(5325 * MB) == "5.2 GB");
        CHECK(core::str::format_bytes(4 * GB) == "4.0 GiB");
    }

    TEST_CASE("modal_dialog - a prompt aligns its fields and never confirms a warning with Enter") {
        kit_test::kit_test_frame frame;
        enable_keyboard();
        dialog_choice answer = dialog_choice::NONE;
        const std::function<void()> body = [&] {
            if (button("open", {.label = "Open"}, rect::at(math::vec2(20, 20), math::vec2(100, 26)))) {
                open_popup("question");
            }
            modal_dialog prompt("question");
            if (!prompt.open()) {
                return;
            }
            prompt.title("Delete ui?", "asset.problem", colour_token::WARNING, true);
            prompt.form_row("Name");
            (void) button("first", {.label = "One"});
            prompt.form_row("Location");
            (void) button("second", {.label = "Two"});
            const auto result = prompt.buttons({
              .confirm = "Delete", .alternative = "Change Limit...", .cancel = "Cancel",
              .destructive = true, .alternativeLeft = true
            });
            if (result != dialog_choice::NONE) {
                answer = result;
            }
        };
        open_dialog(frame, body);
        const ImGuiWindow *window = popup_window(kit_id("question"));
        REQUIRE(window != nullptr);
        CHECK(window->Size.x == 420.0f);
        CHECK(window->TitleBarHeight == 0.0f);
        const auto *first = find(frame, "first");
        const auto *second = find(frame, "second");
        const auto *action = find(frame, "confirm");
        const auto *other = find(frame, "alternative");
        const auto *cancel = find(frame, "cancel");
        REQUIRE(first != nullptr);
        REQUIRE(second != nullptr);
        REQUIRE(action != nullptr);
        REQUIRE(other != nullptr);
        REQUIRE(cancel != nullptr);
        CHECK(first->bounds.min.x == window->Pos.x + 16 + 90 + 14);
        CHECK(first->bounds.min.x == second->bounds.min.x);
        CHECK(second->bounds.min.y == first->bounds.max.y + 5);
        CHECK(action->text == colour_token::ERR);
        CHECK(other->bounds.min.x == window->Pos.x + 16);
        CHECK(action->bounds.max.x < cancel->bounds.min.x);
        REQUIRE(ImGui::GetCurrentContext()->NavId == cancel->id);
        SUBCASE("Enter cannot confirm") {
            press(frame, ImGuiKey_Enter, body);
            CHECK(answer != dialog_choice::CONFIRM);
        }
        SUBCASE("Escape dismisses a fresh question") {
            REQUIRE(answer == dialog_choice::NONE);
            press(frame, ImGuiKey_Escape, body);
            CHECK(answer == dialog_choice::CANCEL);
        }
    }

    TEST_CASE("modal_dialog - either a warning or a red action starts on Cancel") {
        bool red = false;
        bool escape = false;
        SUBCASE("blue warning and Enter") {}
        SUBCASE("red action and Enter") {
            red = true;
        }
        SUBCASE("blue warning and Escape") {
            escape = true;
        }
        SUBCASE("red action and Escape") {
            red = true;
            escape = true;
        }
        kit_test::kit_test_frame frame;
        enable_keyboard();
        dialog_choice answer = dialog_choice::NONE;
        const std::function<void()> body = [&] {
            if (button("open", {.label = "Open"}, rect::at(math::vec2(20, 20), math::vec2(100, 26)))) {
                open_popup("question");
            }
            modal_dialog prompt("question");
            if (prompt.open()) {
                prompt.title("Proceed?", {}, colour_token::STRONG, !red);
                const auto result = prompt.buttons({.confirm = "Proceed", .cancel = "Cancel", .destructive = red});
                if (result != dialog_choice::NONE) {
                    answer = result;
                }
            }
        };
        open_dialog(frame, body);
        REQUIRE(ImGui::GetCurrentContext()->NavId == CONJURE_REQUIRE_NOT_NULL(find(frame, "cancel")).id);
        if (!escape) {
            press(frame, ImGuiKey_Enter, body);
            CHECK(answer != dialog_choice::CONFIRM);
        } else {
            press(frame, ImGuiKey_Escape, body);
            CHECK(answer == dialog_choice::CANCEL);
        }
    }

    TEST_CASE("modal_dialog - the keyboard starts on the action that is preferred to the body") {
        kit_test::kit_test_frame frame;
        enable_keyboard();
        dialog_choice answer = dialog_choice::NONE;
        const std::function<void()> body = [&] {
            if (button("open", {.label = "Open"}, rect::at(math::vec2(20, 20), math::vec2(100, 26)))) {
                open_popup("move");
            }
            modal_dialog prompt("move");
            if (prompt.open()) {
                (void) button("show", {.label = "Show the 2 Scripts"});
                const auto result = prompt.buttons({.confirm = "Move", .cancel = "Not Now", .focusConfirm = true});
                if (result != dialog_choice::NONE) {
                    answer = result;
                }
            }
        };
        open_dialog(frame, body);
        REQUIRE(ImGui::GetCurrentContext()->NavId == CONJURE_REQUIRE_NOT_NULL(find(frame, "confirm")).id);
        SUBCASE("Enter") {
            press(frame, ImGuiKey_Enter, body);
            CHECK(answer == dialog_choice::CONFIRM);
        }
        SUBCASE("Escape") {
            press(frame, ImGuiKey_Escape, body);
            CHECK(answer == dialog_choice::CANCEL);
        }
    }

    TEST_CASE("modal_dialog - Enter presses the safe action beside a destructive one, never that one") {
        kit_test::kit_test_frame frame;
        enable_keyboard();
        dialog_buttons row = {
            .confirm = "Discard", .alternative = "Keep", .cancel = "Cancel", .destructive = true,
            .primaryAlternative = true
        };
        dialog_choice expected = dialog_choice::ALTERNATIVE;
        SUBCASE("with a way out") {}
        SUBCASE("without one") {
            row.cancel = {};
        }
        SUBCASE("a disabled one takes no Enter") {
            row.alternativeEnabled = false;
            row.cancel = {};
            expected = dialog_choice::NONE;
        }
        dialog_choice answer = dialog_choice::NONE;
        const std::function<void()> body = [&] {
            if (button("open", {.label = "Open"}, rect::at(math::vec2(20, 20), math::vec2(100, 26)))) {
                open_popup("recovery");
            }
            modal_dialog prompt("recovery");
            if (prompt.open()) {
                prompt.title("File Recovery", {}, colour_token::STRONG);
                const auto result = prompt.buttons(row);
                if (result != dialog_choice::NONE) {
                    answer = result;
                }
            }
        };
        open_dialog(frame, body);
        const auto &keep = CONJURE_REQUIRE_NOT_NULL(find(frame, "alternative"));
        CHECK(keep.has(item_state_flags::DISABLED) == !row.alternativeEnabled);
        if (row.alternativeEnabled) {
            CHECK(ImGui::GetCurrentContext()->NavId == keep.id);
        }
        press(frame, ImGuiKey_Enter, body);
        CHECK(answer == expected);
    }

    TEST_CASE("modal_dialog - opens centred and dims behind it, the kit's title row, body and buttons fit content") {
        kit_test::kit_test_frame frame;
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        const token_set &tokens = frame.kit().tokens();
        dialog_fixture dialog;
        const std::function<void()> body = [&] {
            dialog.draw();
        };
        frames(frame, body, 2);
        CHECK_FALSE(dialog.dialogOpen);
        open_dialog(frame, body);
        REQUIRE(dialog.dialogOpen);
        CHECK(dialog.appeared);
        const ImGuiWindow *window = popup_window(kit_id("unsaved"));
        REQUIRE(window != nullptr);
        CHECK((window->Flags & ImGuiWindowFlags_Modal) != 0);
        // The title row is ImGui's title bar, as tall as the header and its rule, which the body scrolls under.
        CHECK(window->TitleBarHeight == 28.0f + 1.0f);
        CHECK(window->Size.x == DIALOG_MIN_WIDTH);
        CHECK(window->Pos.x + window->Size.x * 0.5f == doctest::Approx(400.0f).epsilon(0.01));
        CHECK(window->Pos.y + window->Size.y * 0.5f == doctest::Approx(300.0f).epsilon(0.01));

        // The title: a passive DIALOG item keyed as the dialog, HEADING in strong, along the top edge.
        const record_item *title = find(frame, "unsaved");
        REQUIRE(title != nullptr);
        CHECK(title->kind == widget_kind::DIALOG);
        CHECK(frame.kit().record().text_of(*title) == "Unsaved changes");
        CHECK(title->role == type_role::HEADING);
        CHECK(title->text == colour_token::STRONG);
        CHECK(title->bounds.min.y == window->Pos.y);
        CHECK(title->bounds.height() == 28.0f);
        CHECK(title->bounds.min.x == window->Pos.x + 12.0f);
        const rect band{math::vec2(window->Pos.x, window->Pos.y), math::vec2(window->Pos.x + window->Size.x,
          window->Pos.y + 28.0f)};
        CHECK(vertices_in(*window->DrawList, tokens.colour(colour_token::HEAD), band) > 0);

        // The body DIALOG_PADDING below the title's line, the row DIALOG_PADDING below the body, and as much below it.
        const record_item *text = label_with(frame, dialog.text);
        REQUIRE(text != nullptr);
        CHECK(text->bounds.min.y == window->Pos.y + 28.0f + 1.0f + 12.0f);
        CHECK(text->bounds.min.x == window->Pos.x + 12.0f);
        const record_item *row = find(frame, "buttons");
        REQUIRE(row != nullptr);
        CHECK(row->bounds.min.y == text->bounds.max.y + 12.0f);
        CHECK(window->Pos.y + window->Size.y == doctest::Approx(row->bounds.max.y + 12.0f));
        // The buttons right-aligned: Save (primary), Discard, Cancel, GAP_ROW apart.
        const record_item *save = find(frame, "confirm");
        const record_item *discard = find(frame, "alternative");
        const record_item *cancel = find(frame, "cancel");
        REQUIRE(save != nullptr);
        REQUIRE(discard != nullptr);
        REQUIRE(cancel != nullptr);
        CHECK(save->fill == colour_token::ACCENT_FILL);
        CHECK(cancel->fill == colour_token::CONTROL);
        CHECK(cancel->bounds.max.x == doctest::Approx(window->Pos.x + window->Size.x - 12.0f));
        CHECK(discard->bounds.max.x + 6.0f == doctest::Approx(cancel->bounds.min.x));
        CHECK(save->bounds.max.x + 6.0f == doctest::Approx(discard->bounds.min.x));

        // The dim: ImGui's ModalWindowDimBg, the shade (black at the theme's opacity, which never lightens what it
        // covers), across the viewport, behind the dialog in its list; the dialog's edge is the popups' edge.
        const theme_colour &dim = tokens.colour(colour_token::SHADE);
        CHECK(dim == theme_colour{0, 0, 0, dim.a});
        CHECK(kit_test::count_vertices(*window->DrawList, dim) >= 4);
        const rect dimmed = kit_test::vertex_bounds(*window->DrawList, dim);
        CHECK(dimmed.min == math::vec2(0.0f, 0.0f));
        CHECK(dimmed.max == math::vec2(800.0f, 600.0f));
        theme_colour lineDim = tokens.colour(colour_token::LINE2);
        lineDim.a = static_cast<u8>(std::lround(0.6f * 255.0f));
        CHECK(kit_test::count_vertices(*window->DrawList, lineDim) == 0);
        CHECK(vertices_in(*window->DrawList, tokens.colour(colour_token::PANEL), bounds_of(*window)) > 0);
        CHECK(vertices_in(*window->DrawList, tokens.colour(colour_token::POPUP_LINE), bounds_of(*window)) >= 8);

        // A body wider than the least width widens the dialog to it.
        dialog.text = std::string(80, 'w');
        frames(frame, body, 3);
        window = popup_window(kit_id("unsaved"));
        REQUIRE(window != nullptr);
        CHECK(window->Size.x == doctest::Approx(80.0f * 7.2f + 24.0f));
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("modal_dialog - each button reports its choice, the caller closes it and the focus goes back") {
        constexpr std::array<dialog_choice, 4> CHOICES = {
            dialog_choice::CONFIRM, dialog_choice::EXTRA, dialog_choice::ALTERNATIVE, dialog_choice::CANCEL,
        };
        for (const dialog_choice expected : CHOICES) {
            CAPTURE(to_string(expected));
            kit_test::kit_test_frame frame;
            dialog_fixture dialog;
            dialog.buttonRow.extra = "Save As...";
            const std::function<void()> body = [&] {
                dialog.draw();
            };
            open_dialog(frame, body);
            REQUIRE(dialog.dialogOpen);
            // The buttons are keyed as their choices are named.
            const std::string_view key = to_string(expected);
            click(frame, centre_of(frame, key), body);
            REQUIRE(dialog.choices.size() == 1);
            CHECK(dialog.choices[0] == expected);
            frames(frame, body);
            CHECK_FALSE(dialog.dialogOpen);
            CHECK(ImGui::GetCurrentContext()->NavWindow == ImGui::FindWindowByName("Kit"));
        }
    }

    TEST_CASE("modal_dialog - the cross in the title cancels, and is missing where one of several answers is needed") {
        struct wanted {
            std::string_view name = {};
            dialog_buttons row = {};
            bool cross = false;
        };
        const std::array<wanted, 4> rows = {{
            {"with Cancel", {.confirm = "Save", .alternative = "Discard", .cancel = "Cancel"}, true},
            {"a red answer", {.confirm = "Delete", .cancel = "Cancel", .destructive = true}, true},
            {"only OK", {.confirm = "OK"}, true},
            {"two answers", {.confirm = "Keep", .alternative = "Discard"}, false},
        }};
        for (const bool prompt : {true, false}) {
            CAPTURE(prompt);
            for (const auto &item : rows) {
                CAPTURE(item.name);
                kit_test::kit_test_frame frame;
                std::vector<dialog_choice> answers = {};
                const std::function<void()> body = [&] {
                    if (button("open", {.label = "Open"}, rect::at(math::vec2(20, 20), math::vec2(100, 26)))) {
                        open_popup("question");
                    }
                    modal_dialog dialog("question", {.title = "A Question", .prompt = prompt});
                    if (!dialog.open()) {
                        return;
                    }
                    if (prompt) {
                        dialog.title("A Question", {}, colour_token::STRONG);
                    }
                    label({.text = "Which one?"});
                    if (const auto answer = dialog.buttons(item.row); answer != dialog_choice::NONE) {
                        answers.push_back(answer);
                    }
                };
                open_dialog(frame, body);
                const auto *cross = find(frame, "prompt_close");
                REQUIRE((cross != nullptr) == item.cross);
                if (!item.cross) {
                    continue;
                }
                const auto *title = find(frame, "question");
                const auto *window = popup_window(kit_id("question"));
                REQUIRE(title != nullptr);
                REQUIRE(window != nullptr);
                CHECK(cross->has(item_state_flags::VISIBLE));
                CHECK(std::abs(cross->bounds.centre().y - title->bounds.centre().y) <= 1.0f);
                CHECK(cross->bounds.max.x < window->Pos.x + window->Size.x);
                CHECK(cross->bounds.max.x > window->Pos.x + window->Size.x - 24.0f);
                click(frame, cross->bounds.centre(), body);
                REQUIRE(answers.size() == 1);
                CHECK(answers[0] == dialog_choice::CANCEL);
            }
        }
    }

    TEST_CASE("modal_dialog - the cross leaves the size of a dialog and the place of its keyboard as they were") {
        for (const bool cross : {true, false}) {
            CAPTURE(cross);
            kit_test::kit_test_frame frame;
            enable_keyboard();
            const std::function<void()> body = [&] {
                if (button("open", {.label = "Open"}, rect::at(math::vec2(20, 20), math::vec2(100, 26)))) {
                    open_popup("question");
                }
                modal_dialog dialog("question");
                if (!dialog.open()) {
                    return;
                }
                dialog.title("A Question", {}, colour_token::STRONG);
                (void) dialog.buttons({
                  .confirm = "Keep", .alternative = cross ? "" : "Discard", .cancel = cross ? "Cancel" : "",
                  .focusConfirm = true
                });
            };
            open_dialog(frame, body);
            REQUIRE((find(frame, "prompt_close") != nullptr) == cross);
            const auto *window = popup_window(kit_id("question"));
            const auto *confirm = find(frame, "confirm");
            REQUIRE(window != nullptr);
            REQUIRE(confirm != nullptr);
            CHECK(window->Size.x == 420.0f);
            CHECK(window->Size.y == 16.0f + PROMPT_TITLE_HEIGHT + 16.0f + 26.0f + 16.0f);
            CHECK_FALSE(window->ScrollbarX);
            CHECK(ImGui::GetCurrentContext()->NavId == confirm->id);
        }
    }

    TEST_CASE("modal_dialog - a title wraps before the cross rather than run under it") {
        kit_test::kit_test_frame frame;
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        const f32 line = 420.0f - 2.0f * 16.0f;
        // The title is drawn a quarter larger than its role. Word by word, until it reaches into the cross's room.
        const auto width = [&](std::string_view text) { return metrics.measure(type_role::HEADING, text).x * 1.25f; };
        std::string title = "I";
        while (width(title) <= line - prompt_close_room(frame.kit().tokens())) {
            title += " I";
        }
        REQUIRE(width(title) <= line);
        const std::string shorter = title.substr(0, title.size() - 2);
        const std::string *shown = &shorter;
        const std::function<void()> body = [&] {
            if (button("open", {.label = "Open"}, rect::at(math::vec2(20, 20), math::vec2(100, 26)))) {
                open_popup("question");
            }
            modal_dialog dialog("question");
            if (dialog.open()) {
                dialog.title(*shown, {}, colour_token::STRONG);
                (void) dialog.buttons({.confirm = "Keep", .cancel = "Cancel"});
            }
        };
        open_dialog(frame, body);
        const auto height = [&] {
            const auto &record = frame.kit().record();
            const auto items = record.items();
            const auto item = std::ranges::find_if(items, [&](const record_item &one) {
                return one.kind == widget_kind::DIALOG && record.text_of(one) == *shown;
            });
            REQUIRE(item != items.end());
            return item->bounds.height();
        };
        CHECK(height() == PROMPT_TITLE_HEIGHT);
        shown = &title;
        frames(frame, body, 3);
        CHECK(height() == 2.0f * PROMPT_TITLE_HEIGHT);
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("modal_dialog - a fourth button stands second, and one alone at the left leaves no hole in the row") {
        for (const bool left : {false, true}) {
            CAPTURE(left);
            kit_test::kit_test_frame frame;
            dialog_fixture dialog;
            // Wider than the four buttons, so the row has room to spare at its left.
            dialog.minWidth = 700.0f;
            dialog.buttonRow.extra = "Save As...";
            dialog.buttonRow.alternativeLeft = left;
            const std::function<void()> body = [&] {
                dialog.draw();
            };
            open_dialog(frame, body);
            const record_item *row = find(frame, "buttons");
            const record_item *confirm = find(frame, "confirm");
            const record_item *extra = find(frame, "extra");
            const record_item *alternative = find(frame, "alternative");
            const record_item *cancel = find(frame, "cancel");
            REQUIRE(row != nullptr);
            REQUIRE(confirm != nullptr);
            REQUIRE(extra != nullptr);
            REQUIRE(alternative != nullptr);
            REQUIRE(cancel != nullptr);
            CHECK(cancel->bounds.max.x == doctest::Approx(row->bounds.max.x));
            CHECK(extra->bounds.min.x == doctest::Approx(confirm->bounds.max.x + 6.0f));
            if (left) {
                CHECK(alternative->bounds.min.x == doctest::Approx(row->bounds.min.x));
                CHECK(alternative->bounds.max.x < confirm->bounds.min.x);
                CHECK(cancel->bounds.min.x == doctest::Approx(extra->bounds.max.x + 6.0f));
            } else {
                CHECK(alternative->bounds.min.x == doctest::Approx(extra->bounds.max.x + 6.0f));
                CHECK(cancel->bounds.min.x == doctest::Approx(alternative->bounds.max.x + 6.0f));
            }
        }
    }

    TEST_CASE("modal_dialog - Enter confirms and Escape cancels, and the dialog stays until the caller closes it") {
        kit_test::kit_test_frame frame;
        enable_keyboard();
        dialog_fixture dialog;
        dialog.closeOnChoice = false;
        const std::function<void()> body = [&] {
            dialog.draw();
        };
        open_dialog(frame, body);
        press(frame, ImGuiKey_Enter, body);
        REQUIRE(dialog.choices.size() == 1);
        CHECK(dialog.choices[0] == dialog_choice::CONFIRM);
        CHECK(dialog.dialogOpen);
        press(frame, ImGuiKey_KeypadEnter, body);
        REQUIRE(dialog.choices.size() == 2);
        CHECK(dialog.choices[1] == dialog_choice::CONFIRM);
        press(frame, ImGuiKey_Escape, body);
        REQUIRE(dialog.choices.size() == 3);
        CHECK(dialog.choices[2] == dialog_choice::CANCEL);
        CHECK(dialog.dialogOpen);
    }

    TEST_CASE("modal_dialog - a disabled default button takes no press or Enter, and without buttons Escape cancels") {
        kit_test::kit_test_frame frame;
        enable_keyboard();
        dialog_fixture dialog;
        dialog.closeOnChoice = false;
        dialog.buttonRow.confirmEnabled = false;
        const std::function<void()> body = [&] {
            dialog.draw();
        };
        open_dialog(frame, body);
        const record_item *save = find(frame, "confirm");
        REQUIRE(save != nullptr);
        CHECK(save->has(item_state_flags::DISABLED));
        click(frame, save->bounds.centre(), body);
        press(frame, ImGuiKey_Enter, body);
        CHECK(dialog.choices.empty());

        dialog.buttonRow = {};
        frames(frame, body, 2);
        CHECK(find(frame, "buttons") == nullptr);
        press(frame, ImGuiKey_Enter, body);
        CHECK(dialog.choices.empty());
        press(frame, ImGuiKey_Escape, body);
        REQUIRE(dialog.choices.size() == 1);
        CHECK(dialog.choices[0] == dialog_choice::CANCEL);
    }

    TEST_CASE("regression - phase4a panels-8 a destructive default takes its press alone, never Enter") {
        kit_test::kit_test_frame frame;
        enable_keyboard();
        dialog_fixture dialog;
        dialog.closeOnChoice = false;
        dialog.buttonRow.destructive = true;
        const std::function<void()> body = [&] {
            dialog.draw();
        };
        open_dialog(frame, body);
        // Enter and keypad Enter do nothing; Escape still cancels.
        press(frame, ImGuiKey_Enter, body);
        press(frame, ImGuiKey_KeypadEnter, body);
        CHECK(dialog.choices.empty());
        CHECK(dialog.dialogOpen);
        // A press of the button confirms.
        const record_item *confirm = find(frame, "confirm");
        REQUIRE(confirm != nullptr);
        CHECK_FALSE(confirm->has(item_state_flags::DISABLED));
        click(frame, confirm->bounds.centre(), body);
        REQUIRE(dialog.choices.size() == 1);
        CHECK(dialog.choices[0] == dialog_choice::CONFIRM);
        press(frame, ImGuiKey_Escape, body);
        REQUIRE(dialog.choices.size() == 2);
        CHECK(dialog.choices[1] == dialog_choice::CANCEL);
    }

    TEST_CASE("modal_dialog - a note is a muted line between the body and the buttons") {
        kit_test::kit_test_frame frame;
        dialog_fixture dialog;
        const std::function<void()> body = [&] {
            dialog.draw();
        };
        open_dialog(frame, body);
        const record_item *without = find(frame, "buttons");
        const record_item *title = find(frame, "unsaved");
        REQUIRE(without != nullptr);
        REQUIRE(title != nullptr);
        const f32 before = without->bounds.min.y - title->bounds.max.y;

        dialog.note = "The file on the disk stays as it is.";
        frames(frame, body, 2);
        const record_item *text = label_with(frame, dialog.text);
        const record_item *note = label_with(frame, dialog.note);
        const record_item *row = find(frame, "buttons");
        title = find(frame, "unsaved");
        REQUIRE(text != nullptr);
        REQUIRE(note != nullptr);
        REQUIRE(row != nullptr);
        REQUIRE(title != nullptr);
        CHECK(note->text == colour_token::MUTED);
        CHECK(note->role == type_role::BODY);
        CHECK(note->bounds.min.x == text->bounds.min.x);
        CHECK(note->bounds.min.y >= text->bounds.max.y);
        CHECK(row->bounds.min.y >= note->bounds.max.y);
        // The row moved down by the line and the body's spacing alone.
        const f32 added = note->bounds.height() + frame.kit().tokens().px(metric::GAP_ROW);
        CHECK(row->bounds.min.y - title->bounds.max.y == doctest::Approx(before + added));
    }

    TEST_CASE("modal_dialog - the key press that opens a dialog does not answer it") {
        kit_test::kit_test_frame frame;
        enable_keyboard();
        dialog_fixture dialog;
        dialog.closeOnChoice = false;
        // What the same key answers once it is pressed again.
        dialog_choice again = dialog_choice::CONFIRM;
        ImGuiKey key = ImGuiKey_Enter;
        SUBCASE("a default button") {
            dialog.buttonRow = {.confirm = "Open", .cancel = "Cancel"};
        }
        SUBCASE("a default button and an alternative, by keypad Enter") {
            key = ImGuiKey_KeypadEnter;
        }
        SUBCASE("a single button that closes it") {
            dialog.buttonRow = {.confirm = "OK"};
        }
        SUBCASE("a field that takes the focus") {
            dialog.buttonRow = {.confirm = "Create", .cancel = "Cancel"};
            dialog.withField = true;
            dialog.focusField = true;
        }
        SUBCASE("a default button that destroys something") {
            // Enter is never its confirm button's. With ImGui's keyboard cursor hidden, as here, it presses nothing;
            // the case below has it shown.
            dialog.buttonRow.destructive = true;
            again = dialog_choice::NONE;
        }
        SUBCASE("a cancel button alone, by Escape") {
            dialog.buttonRow = {.cancel = "Close"};
            key = ImGuiKey_Escape;
            again = dialog_choice::CANCEL;
        }
        bool opens = false;
        const std::function<void()> body = [&] {
            // Whatever the editor opens a dialog for, it does so in the frame of the key press.
            if (opens && ImGui::IsKeyPressed(key, false)) {
                open_popup("unsaved");
            }
            dialog.draw();
        };
        frames(frame, body, 2);
        opens = true;
        kit_test::key(key, true);
        frames(frame, body, 12);
        CHECK(dialog.dialogOpen);
        CHECK(dialog.choices.empty());
        kit_test::key(key, false);
        frames(frame, body);
        opens = false;
        REQUIRE(dialog.dialogOpen);
        REQUIRE(dialog.choices.empty());
        press(frame, key, body);
        const std::vector<dialog_choice> expected(again == dialog_choice::NONE ? 0 : 1, again);
        CHECK(dialog.choices == expected);
    }

    TEST_CASE("modal_dialog - a destructive dialog opened by Enter takes the next Enter as Cancel") {
        kit_test::kit_test_frame frame;
        enable_keyboard();
        dialog_fixture dialog;
        dialog.closeOnChoice = false;
        dialog.buttonRow.destructive = true;
        const std::function<void()> body = [&] {
            dialog.draw();
        };
        frames(frame, body, 2);
        const ImGuiContext &context = *ImGui::GetCurrentContext();
        const u32 opener = find(frame, "open")->id;
        for (i32 tab = 0; tab < 3 && !(context.NavId == opener && context.NavCursorVisible); ++tab) {
            press(frame, ImGuiKey_Tab, body);
        }
        REQUIRE(context.NavId == opener);
        REQUIRE(context.NavCursorVisible);
        press(frame, ImGuiKey_Enter, body);
        frames(frame, body, 12);
        REQUIRE(dialog.dialogOpen);
        REQUIRE(dialog.choices.empty());
        REQUIRE(context.NavCursorVisible);
        press(frame, ImGuiKey_Enter, body);
        REQUIRE(dialog.choices.size() == 1);
        CHECK(dialog.choices[0] == dialog_choice::CANCEL);
    }

    TEST_CASE("modal_dialog - Enter on another button the keyboard focused presses that one, not the default") {
        kit_test::kit_test_frame frame;
        enable_keyboard();
        dialog_fixture dialog;
        dialog.closeOnChoice = false;
        const std::function<void()> body = [&] {
            dialog.draw();
        };
        open_dialog(frame, body);
        const u32 cancel = find(frame, "cancel")->id;
        ImGuiContext &context = *ImGui::GetCurrentContext();
        for (i32 tab = 0; tab < 6 && context.NavId != cancel; ++tab) {
            press(frame, ImGuiKey_Tab, body);
        }
        REQUIRE(context.NavId == cancel);
        REQUIRE(context.NavCursorVisible);
        press(frame, ImGuiKey_Enter, body);
        REQUIRE(dialog.choices.size() == 1);
        CHECK(dialog.choices[0] == dialog_choice::CANCEL);
    }

    TEST_CASE("modal_dialog - Enter on a body button the keyboard focused presses that one, not the default") {
        kit_test::kit_test_frame frame;
        enable_keyboard();
        dialog_fixture dialog;
        dialog.withList = true;
        dialog.closeOnChoice = false;
        const std::function<void()> body = [&] {
            dialog.draw();
        };
        open_dialog(frame, body);
        const u32 choose = find(frame, "choose")->id;
        ImGuiContext &context = *ImGui::GetCurrentContext();
        for (i32 tab = 0; tab < 6 && (context.NavId != choose || !context.NavCursorVisible); ++tab) {
            press(frame, ImGuiKey_Tab, body);
        }
        REQUIRE(context.NavId == choose);
        press(frame, ImGuiKey_Enter, body);
        frames(frame, body, 2);
        CHECK(dialog.choices.empty());
        CHECK_FALSE(list_rows(frame).empty());
    }

    TEST_CASE("modal_dialog - Enter that ends a field's edit commits and confirms, and Escape cancels only the edit") {
        kit_test::kit_test_frame frame;
        enable_keyboard();
        dialog_fixture dialog;
        dialog.withField = true;
        dialog.closeOnChoice = false;
        const std::function<void()> body = [&] {
            dialog.draw();
        };
        open_dialog(frame, body);
        click(frame, centre_of(frame, "##path"), body);
        frames(frame, body);
        REQUIRE(dialog.edit.started);
        kit_test::type_text("2");
        frames(frame, body, 2);
        press(frame, ImGuiKey_Enter, body);
        CHECK(dialog.edit.committed);
        CHECK(dialog.path == "scenes/level2");
        REQUIRE(dialog.choices.size() == 1);
        CHECK(dialog.choices[0] == dialog_choice::CONFIRM);

        // Escape during an edit ends the edit and leaves the dialog; the next Escape cancels it.
        dialog.edit = {};
        click(frame, centre_of(frame, "##path"), body);
        frames(frame, body);
        REQUIRE(dialog.edit.started);
        kit_test::type_text("x");
        frames(frame, body, 2);
        press(frame, ImGuiKey_Escape, body);
        CHECK(dialog.edit.cancelled);
        CHECK(dialog.path == "scenes/level2");
        CHECK(dialog.choices.size() == 1);
        press(frame, ImGuiKey_Escape, body);
        REQUIRE(dialog.choices.size() == 2);
        CHECK(dialog.choices[1] == dialog_choice::CANCEL);
    }

    TEST_CASE("modal_dialog - a field focused as it appears: one Escape cancels, after typing the first reverts") {
        for (const bool typed : {false, true}) {
            CAPTURE(typed);
            kit_test::kit_test_frame frame;
            enable_keyboard();
            dialog_fixture dialog;
            dialog.withField = true;
            dialog.focusField = true;
            dialog.closeOnChoice = false;
            const std::function<void()> body = [&] {
                dialog.draw();
            };
            open_dialog(frame, body);
            // The field has the keyboard as the dialog appears.
            CHECK(dialog.edit.started);
            CHECK(ImGui::GetActiveID() == find(frame, "##path")->id);
            if (typed) {
                // A changed text: the first Escape puts it back and is the edit's alone.
                kit_test::type_text("x");
                frames(frame, body, 2);
                press(frame, ImGuiKey_Escape, body);
                CHECK(dialog.edit.cancelled);
                CHECK(dialog.choices.empty());
                CHECK(ImGui::GetActiveID() == 0);
            }
            // Nothing to put back: Escape is the dialog's Cancel.
            press(frame, ImGuiKey_Escape, body);
            REQUIRE(dialog.choices.size() == 1);
            CHECK(dialog.choices[0] == dialog_choice::CANCEL);
            CHECK(dialog.path == "scenes/level");
        }
    }

    TEST_CASE("modal_dialog - keyboard only: Tab opens a field for typing, Enter commits and confirms") {
        kit_test::kit_test_frame frame;
        enable_keyboard();
        dialog_fixture dialog;
        dialog.withField = true;
        dialog.closeOnChoice = false;
        const std::function<void()> body = [&] {
            dialog.draw();
        };
        open_dialog(frame, body);
        const u32 field = find(frame, "##path")->id;
        ImGuiContext &context = *ImGui::GetCurrentContext();
        for (i32 tab = 0; tab < 6 && context.ActiveId != field; ++tab) {
            REQUIRE_FALSE(dialog.edit.started);
            press(frame, ImGuiKey_Tab, body);
        }
        REQUIRE(context.NavId == field);
        REQUIRE(context.ActiveId == field);
        CHECK(dialog.edit.started);
        CHECK(dialog.choices.empty());
        kit_test::type_text("3");
        frames(frame, body, 2);
        press(frame, ImGuiKey_Enter, body);
        CHECK(dialog.edit.committed);
        REQUIRE(dialog.choices.size() == 1);
        CHECK(dialog.choices[0] == dialog_choice::CONFIRM);
    }

    TEST_CASE("modal_dialog - the key that closes or chooses in a popup above it is not the dialog's") {
        kit_test::kit_test_frame frame;
        enable_keyboard();
        dialog_fixture dialog;
        dialog.withList = true;
        dialog.closeOnChoice = false;
        const std::function<void()> body = [&] {
            dialog.draw();
        };
        open_dialog(frame, body);
        click(frame, centre_of(frame, "choose"), body);
        frames(frame, body, 2);
        REQUIRE_FALSE(list_rows(frame).empty());
        press(frame, ImGuiKey_Escape, body);
        frames(frame, body);
        CHECK(list_rows(frame).empty());
        CHECK(dialog.choices.empty());
        CHECK(dialog.dialogOpen);

        click(frame, centre_of(frame, "choose"), body);
        frames(frame, body, 2);
        REQUIRE_FALSE(list_rows(frame).empty());
        press(frame, ImGuiKey_Enter, body);
        frames(frame, body);
        REQUIRE(dialog.listChoice.has_value());
        CHECK(*dialog.listChoice == 0);
        CHECK(dialog.choices.empty());
        CHECK(dialog.dialogOpen);

        // With nothing above it, the keys are the dialog's again.
        press(frame, ImGuiKey_Escape, body);
        REQUIRE(dialog.choices.size() == 1);
        CHECK(dialog.choices[0] == dialog_choice::CANCEL);
    }

    TEST_CASE("modal_dialog - nothing behind it takes the pointer while it is open") {
        kit_test::kit_test_frame frame;
        dialog_fixture dialog;
        i32 behind = 0;
        const rect area = rect::at(math::vec2(20.0f, 500.0f), math::vec2(100.0f, 26.0f));
        const std::function<void()> body = [&] {
            behind += button("behind", {.label = "Behind"}, area) ? 1 : 0;
            dialog.draw();
        };
        open_dialog(frame, body);
        click(frame, area.centre(), body);
        CHECK(behind == 0);
        CHECK(dialog.dialogOpen);
    }

    /*=======================================================================*/
    // The kit's alone, and allocation-free

    TEST_CASE("popups - zero canary vertices and zero stock items in every popup, in every built-in theme at 100 and "
      "150 % [kit_conformance]") {
        kit_test::kit_test_frame frame;
        frame.kit().set_canary_enabled(true);
        main_menu menus;
        list_fixture list;
        list.rows = {list_row{.text = "Player > Transform > position", .detail = "(1.00, 2.00, 0.00)"}};
        dialog_fixture dialog;
        dialog.withField = true;
        dialog.closeOnChoice = false;
        const std::function<void()> menuBody = [&] {
            const stock_canary_scope canary;
            menus.draw();
        };
        const std::function<void()> listBody = [&] {
            const stock_canary_scope canary;
            list.draw();
        };
        const std::function<void()> contextBody = [&] {
            const stock_canary_scope canary;
            if (const context_menu menu("background", {.target = context_target::WINDOW}); menu.open()) {
                (void) menu_item("Create", {.label = "Create", .shortcut = "Ctrl+N", .icon = "action.add"});
                menu_separator();
                (void) menu_item("Delete", {.label = "Delete", .emphasis = tone::ERR, .checked = true});
            }
        };
        const std::function<void()> dialogBody = [&] {
            const stock_canary_scope canary;
            dialog.draw();
            show_tooltip(HINT);
        };
        kit_test::kit_probe_scope probe;
        // Every theme at both scales over one open scene; 'settle' draws it back into shape after the scale changed.
        const auto sweep = [&](
          const std::function<void()> &body,
          std::string_view scene,
          const std::function<void()> &settle
        ) {
            for (const std::string_view name : kit_test::builtin_theme_names()) {
                for (const f32 scale : SCALES) {
                    CAPTURE(scene);
                    CAPTURE(name);
                    CAPTURE(scale);
                    frame.kit().apply_theme(kit_test::builtin(name), scale);
                    frames(frame, body);
                    settle();
                    probe.reset();
                    frames(frame, body);
                    CHECK(frame.last_canary().vertices == 0);
                    CHECK(kit_test::canary_vertices() == 0);
                    CHECK(probe.stock_items() == 0);
                    CHECK(probe.kit_items() > 0);
                }
            }
            frame.kit().apply_theme(kit_test::builtin("Midnight"));
        };

        // The File menu with its submenu open.
        open_file_menu(frame, menuBody);
        sweep(menuBody, "menus", [&] {
            frame.set_mouse(centre_of(frame, "Recent projects"), false);
            frames(frame, menuBody, 3);
            CHECK(shown_window(SUBMENU_WINDOW) != nullptr);
        });
        click(frame, AWAY, menuBody);

        // The popup list.
        frames(frame, listBody, 2);
        click(frame, list.anchor.centre(), listBody);
        frames(frame, listBody, 2);
        sweep(listBody, "list", [&] {
            frames(frame, listBody, 2);
            CHECK(list.listOpen);
        });
        click(frame, AWAY, listBody);

        // A context menu.
        frames(frame, contextBody, 2);
        right_click(frame, math::vec2(400.0f, 300.0f), contextBody);
        frames(frame, contextBody, 2);
        sweep(contextBody, "context menu", [&] {
            frames(frame, contextBody, 2);
            CHECK(find(frame, "Create") != nullptr);
        });
        click(frame, AWAY, contextBody);

        // The dialog with a field, its buttons and a tooltip over it.
        open_dialog(frame, dialogBody);
        sweep(dialogBody, "dialog and tooltip", [&] {
            frames(frame, dialogBody, 2);
            CHECK(dialog.dialogOpen);
            CHECK(tooltip_window() != nullptr);
        });
    }

    TEST_CASE("popups - steady frames of open menus, a list and a dialog allocate nothing") {
        kit_test::kit_test_frame frame;
        main_menu menus;
        list_fixture list;
        list.rows.assign(40, list_row{.text = "Player > Transform > position", .detail = "(1.00, 2.00, 0.00)"});
        dialog_fixture dialog;
        dialog.withField = true;
        dialog.note = "The file on the disk stays as it is.";
        const std::function<void()> menuBody = [&] {
            menus.draw();
        };
        const std::function<void()> listBody = [&] {
            list.draw();
        };
        const std::function<void()> dialogBody = [&] {
            dialog.draw();
        };
        open_file_menu(frame, menuBody);
        frame.set_mouse(centre_of(frame, "Recent projects"), false);
        frames(frame, menuBody, 4);
        REQUIRE(shown_window(SUBMENU_WINDOW) != nullptr);
        CONJURE_CHECK_NO_ALLOCATIONS((void) frame.frame(menuBody));

        click(frame, AWAY, menuBody);
        frames(frame, listBody, 2);
        click(frame, list.anchor.centre(), listBody);
        frames(frame, listBody, 3);
        REQUIRE(list.listOpen);
        CONJURE_CHECK_NO_ALLOCATIONS((void) frame.frame(listBody));

        click(frame, AWAY, listBody);
        open_dialog(frame, dialogBody);
        REQUIRE(dialog.dialogOpen);
        CONJURE_CHECK_NO_ALLOCATIONS((void) frame.frame(dialogBody));
    }

    /*=======================================================================*/
    // Tooltips

    TEST_CASE("tooltip_size - the text with PAD_SEARCH across and 4 px down, at the kit's scale") {
        const token_set tokens = make_token_set(kit_test::builtin("Midnight"));
        CHECK(tooltip_size(math::vec2(100.0f, 16.0f), tokens) == math::vec2(116.0f, 24.0f));
        const token_set larger = make_token_set(kit_test::builtin("Midnight"), 1.5f);
        CHECK(tooltip_size(math::vec2(100.0f, 16.0f), larger) == math::vec2(124.0f, 28.0f));
        CHECK(tooltip_size(math::vec2(0.0f, 0.0f), tokens) == math::vec2(16.0f, 8.0f));
    }

    TEST_CASE("tooltip - shows once the pointer rests on the widget submitted last, as a kit label") {
        kit_test::kit_test_frame frame;
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        const rect area = rect::at(math::vec2(100.0f, 100.0f), math::vec2(28.0f, 26.0f));
        bool shown = false;
        const std::function<void()> body = [&] {
            (void) icon_button("undo", {.icon = "history.undo", .label = HINT}, area);
            shown = tooltip(HINT);
        };
        (void) frame.frame(body);
        frame.set_mouse(area.centre(), false);
        (void) frame.frame(body);
        // ImGui's tooltip delay: not at once.
        CHECK_FALSE(shown);
        CHECK(tooltip_window() == nullptr);
        for (i32 rest = 0; rest < 40 && !shown; ++rest) {
            (void) frame.frame(body);
        }
        REQUIRE(shown);
        // An auto-sized window takes its size from the frame before: one more frame at rest.
        (void) frame.frame(body);
        REQUIRE(shown);
        const record_item *text = label_with(frame, HINT);
        REQUIRE(text != nullptr);
        CHECK(text->role == type_role::CAPTION);
        CHECK(text->text == colour_token::BODY_TEXT);
        const ImGuiWindow *window = tooltip_window();
        REQUIRE(window != nullptr);
        CHECK(window->WindowPadding.x == 8.0f);
        CHECK(window->WindowPadding.y == 4.0f);
        CHECK(window->WindowRounding == frame.kit().tokens().px(metric::RADIUS_CONTROL));
        const math::vec2 expected = tooltip_size(metrics.measure(type_role::CAPTION, HINT), frame.kit().tokens());
        // ImGui truncates a window's content size to whole pixels.
        CHECK(window->Size.x == doctest::Approx(expected.x).epsilon(0.02));
        CHECK(window->Size.y == doctest::Approx(expected.y).epsilon(0.02));
        // Away from the widget it goes.
        frame.set_mouse(math::vec2(600.0f, 500.0f), false);
        (void) frame.frame(body);
        CHECK_FALSE(shown);
        CHECK(label_with(frame, HINT) == nullptr);
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("tooltip - never repeats the text its widget shows, unless that is cut or only recorded") {
        static constexpr std::string_view NAME = "main / Level / Car";
        struct wanted {
            std::string_view name = {};
            std::function<void(const rect &)> draw = {};
            f32 width = 0.0f;
            std::string_view text = {};
            bool shown = false;
            f32 inView = 300.0f;        // how much of the widget its panel shows
        };
        const auto text = [](const rect &area) { label({.text = NAME}, area); };
        const auto pressed = [](const rect &area) { (void) button("widget", {.label = NAME}, area); };
        const auto icon = [](const rect &area) {
            (void) icon_button("widget", {.icon = "window.close", .label = NAME}, area);
        };
        const std::array<wanted, 8> cases = {{
            {"a whole label", text, 300.0f, NAME, false},
            {"a whole label half out of view", text, 300.0f, NAME, true, 60.0f},
            {"a cut label", text, 60.0f, NAME, true},
            {"a label with something to add", text, 300.0f, "assets/prefabs/Car.pfab", true},
            {"a whole button", pressed, 300.0f, NAME, false},
            {"a cut button", pressed, 60.0f, NAME, true},
            {"the name of an icon", icon, 28.0f, NAME, true},
            {"a label with a longer text", text, 300.0f, "main / Level / Car (2)", true},
        }};
        for (const auto &item : cases) {
            CAPTURE(item.name);
            kit_test::kit_test_frame frame;
            const fixed_text_metrics metrics;
            frame.kit().set_metrics(&metrics);
            bool shown = false;
            const rect area = rect::at(math::vec2(20.0f, 20.0f), math::vec2(item.width, 26.0f));
            const rect view = rect::at(area.min, math::vec2(std::min(item.width, item.inView), 26.0f));
            const std::function<void()> body = [&] {
                ImGui::PushClipRect(ImVec2(view.min.x, view.min.y), ImVec2(view.max.x, view.max.y), true);
                item.draw(area);
                shown = tooltip(item.text);
                ImGui::PopClipRect();
            };
            frame.set_mouse(view.centre(), false);
            frames(frame, body, 60);
            CHECK(shown == item.shown);
            CHECK((tooltip_window() != nullptr) == item.shown);
            frame.kit().set_metrics(nullptr);
        }
    }

    TEST_CASE("tooltip - a disabled widget shows its tooltip too, which says why it cannot be used") {
        kit_test::kit_test_frame frame;
        const rect area = rect::at(math::vec2(100.0f, 100.0f), math::vec2(28.0f, 26.0f));
        bool shown = false;
        const std::function<void()> body = [&] {
            const disabled_scope off(true);
            (void) icon_button("undo", {.icon = "history.undo", .label = HINT}, area);
            shown = tooltip("Nothing to undo");
        };
        (void) frame.frame(body);
        frame.set_mouse(area.centre(), false);
        for (i32 rest = 0; rest < 40 && !shown; ++rest) {
            (void) frame.frame(body);
        }
        CHECK(shown);
        CHECK(label_with(frame, "Nothing to undo") != nullptr);
    }

    TEST_CASE("tooltip - nothing for an empty text, without a kit context, or while the widget is not hovered") {
        kit_test::kit_test_frame frame;
        const rect area = rect::at(math::vec2(100.0f, 100.0f), math::vec2(28.0f, 26.0f));
        frame.set_mouse(area.centre(), false);
        bool empty = true;
        bool noKit = true;
        bool elsewhere = true;
        const std::function<void()> body = [&] {
            (void) icon_button("undo", {.icon = "history.undo", .label = HINT}, area);
            empty = tooltip({});
            {
                set_current(nullptr);
                noKit = tooltip(HINT);
                show_tooltip(HINT);
                set_current(&frame.kit());
            }
            (void) icon_button("redo", {.icon = "history.redo"}, rect::at(math::vec2(300.0f, 100.0f), area.size()));
            elsewhere = tooltip("Redo");
            show_tooltip({});
        };
        for (i32 rest = 0; rest < 40; ++rest) {
            (void) frame.frame(body);
        }
        CHECK_FALSE(empty);
        CHECK_FALSE(noKit);
        CHECK_FALSE(elsewhere);
        CHECK(tooltip_window() == nullptr);
        CHECK(frame.kit().record().count(widget_kind::LABEL) == 0);
    }

    TEST_CASE("show_tooltip - shows at once at the pointer, whatever is hovered, inside a container too") {
        kit_test::kit_test_frame frame;
        frame.set_mouse(math::vec2(200.0f, 200.0f), false);
        (void) frame.frame([] {
            show_tooltip("Shown at once");
        });
        CHECK(tooltip_window() != nullptr);
        CHECK(label_with(frame, "Shown at once") != nullptr);
    }

    /*=======================================================================*/
    // Review fixes of phase 2

    TEST_CASE("popup_menu and context_menu - their rows share the icon and mark columns of the frame before") {
        kit_test::kit_test_frame frame;
        load_fonts(frame);
        const text_metrics &metrics = frame.kit().metrics();
        const token_set &tokens = frame.kit().tokens();
        const rect opener = rect::at(math::vec2(100.0f, 100.0f), math::vec2(60.0f, 26.0f));
        const rect target = rect::at(math::vec2(400.0f, 100.0f), math::vec2(80.0f, 26.0f));
        // A plain row with a shortcut, a checked row and a row with an icon, as the Widget gallery's sample menu has.
        const auto rows = [] {
            (void) menu_item("Rest", {.label = "Rest", .shortcut = "Ctrl+R"});
            (void) menu_item("Checked", {.label = "Checked", .checked = true});
            (void) menu_item("With an icon", {.label = "With an icon", .icon = "history.undo"});
        };
        const std::function<void()> body = [&] {
            if (button("opener", {.label = "Open"}, opener)) {
                open_popup("sample");
            }
            if (const popup_menu menu("sample"); menu.open()) {
                rows();
            }
            (void) button("target", {.label = "Target"}, target);
            if (const context_menu menu; menu.open()) {
                rows();
            }
        };
        const f32 shortcutWidth = metrics.measure(type_role::CONTROL, "Ctrl+R").x;
        // The plain row lays out in the columns its menu's rows share: its label after the icon column, its shortcut
        // (faint at rest) before the mark column.
        const auto check_plain_row = [&](const ImGuiWindow &window) {
            const record_item *rest = find(frame, "Rest");
            REQUIRE(rest != nullptr);
            const menu_columns shared = {.icon = true, .mark = true};
            const menu_row_parts parts = arrange_menu_row(rest->bounds, shortcutWidth, shared, tokens);
            const ImU32 text = packed_colour(tokens.colour(colour_token::BODY_TEXT));
            const std::optional<rect> label = bounds_in(*window.DrawList, text, rest->bounds);
            REQUIRE(label.has_value());
            CHECK(label->min.x >= parts.label.min.x - 1.0f);
            const ImU32 faint = packed_colour(tokens.colour(colour_token::FAINT));
            const std::optional<rect> shortcut = bounds_in(*window.DrawList, faint, rest->bounds);
            REQUIRE(shortcut.has_value());
            CHECK(shortcut->min.x >= parts.shortcut.min.x - 1.0f);
            CHECK(shortcut->max.x <= parts.shortcut.max.x + 1.0f);
        };
        frames(frame, body, 2);

        click(frame, opener.centre(), body);
        frame.set_mouse(AWAY, false);
        frames(frame, body, 3);
        const ImGuiWindow *menuWindow = popup_window(kit_id("sample"));
        REQUIRE(menuWindow != nullptr);
        check_plain_row(*menuWindow);
        click(frame, AWAY, body);
        REQUIRE(popup_window(kit_id("sample")) == nullptr);

        right_click(frame, target.centre(), body);
        frame.set_mouse(AWAY, false);
        frames(frame, body, 3);
        const ImGuiWindow *contextWindow = popup_window(kit_id("target"));
        REQUIRE(contextWindow != nullptr);
        check_plain_row(*contextWindow);
    }

    TEST_CASE("modal_dialog - taller than the work area, its body and buttons scroll under its title row") {
        kit_test::kit_test_frame frame(math::vec2(800.0f, 240.0f));
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        const token_set &tokens = frame.kit().tokens();
        const rect opener = rect::at(math::vec2(20.0f, 20.0f), math::vec2(100.0f, 26.0f));
        std::vector<dialog_choice> choices = {};
        const std::function<void()> body = [&] {
            if (button("open", {.label = "Open"}, opener)) {
                open_popup("tall");
            }
            modal_dialog dialog("tall", {.title = "Tall"});
            if (!dialog.open()) {
                return;
            }
            for (i32 line = 0; line < 12; ++line) {
                label({.text = "A line of the dialog's body"});
            }
            const dialog_choice choice = dialog.buttons({.confirm = "Create", .cancel = "Cancel"});
            if (choice != dialog_choice::NONE) {
                choices.push_back(choice);
                dialog.close();
            }
        };
        frames(frame, body, 2);
        click(frame, opener.centre(), body);
        frames(frame, body, 12);
        ImGuiWindow *window = popup_window(kit_id("tall"));
        REQUIRE(window != nullptr);
        // ImGui keeps a popup inside the work area: the dialog is as tall as that, and scrolls.
        CHECK(window->Size.y < 240.0f);
        REQUIRE(window->ScrollbarY);
        REQUIRE(window->ScrollMax.y > 0.0f);
        const record_item *cancel = find(frame, "cancel");
        REQUIRE(cancel != nullptr);
        const f32 bottom = window->Pos.y + window->Size.y;
        CHECK(cancel->bounds.max.y > bottom);

        // Scrolled to its end, the button row is inside the dialog, under the title row that stays where it was.
        wheel_to_end(frame, *window, math::vec2(window->Pos.x + 40.0f, window->Pos.y + 60.0f), body);
        CHECK(window->Scroll.y == window->ScrollMax.y);
        cancel = find(frame, "cancel");
        REQUIRE(cancel != nullptr);
        CHECK(cancel->bounds.min.y >= window->Pos.y + window->TitleBarHeight);
        CHECK(cancel->bounds.max.y <= bottom);
        CHECK(cancel->has(item_state_flags::VISIBLE));
        const record_item *title = find(frame, "tall");
        REQUIRE(title != nullptr);
        CHECK(title->bounds.min.y == window->Pos.y);
        CHECK(title->has(item_state_flags::VISIBLE));
        // The scrollbar's grab shows over the dialog's fill, in the scrollbar's column (its colour, controlLine, is
        // the buttons' edge too).
        const ImU32 panel = packed_colour(tokens.colour(colour_token::PANEL));
        const ImU32 grab = ImGui::GetColorU32(ImGuiCol_ScrollbarGrab);
        const rect column = scrollbar_column(*window);
        const int grabVertex = first_vertex_in(*window->DrawList, grab, column);
        REQUIRE(grabVertex >= 0);
        CHECK(grabVertex > last_vertex_in(*window->DrawList, panel, bounds_of(*window)));
        // And the pointer reaches the buttons.
        click(frame, cancel->bounds.centre(), body);
        REQUIRE(choices.size() == 1);
        CHECK(choices[0] == dialog_choice::CANCEL);
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("popup_list - a list that scrolls shows its scrollbar's grab over its fill, and the grab follows") {
        kit_test::kit_test_frame frame;
        list_fixture list;
        list.rows.assign(100, list_row{.text = "Row"});
        list.props.visibleRows = 5;
        const std::function<void()> body = [&] {
            list.draw();
        };
        frames(frame, body, 2);
        click(frame, list.anchor.centre(), body);
        frames(frame, body, 2);
        ImGuiWindow *window = popup_window(kit_id("pins"));
        REQUIRE(window != nullptr);
        REQUIRE(window->ScrollbarY);
        const ImU32 menu = packed_colour(frame.kit().tokens().colour(colour_token::POPUP));
        const ImU32 grab = ImGui::GetColorU32(ImGuiCol_ScrollbarGrab);
        const rect area = bounds_of(*window);
        const rect column = scrollbar_column(*window);
        const int grabVertex = first_vertex_in(*window->DrawList, grab, column);
        REQUIRE(grabVertex >= 0);
        CHECK(grabVertex > last_vertex_in(*window->DrawList, menu, area));
        // At the top, then lower once the list scrolled, inside the scrollbar's column at the list's right edge.
        const std::optional<rect> top = bounds_in(*window->DrawList, grab, column);
        REQUIRE(top.has_value());
        CHECK(top->max.x <= area.max.x);
        CHECK(top->min.x >= area.max.x - ImGui::GetStyle().ScrollbarSize - 1.0f);
        frame.set_mouse(math::vec2(window->Pos.x + 20.0f, window->Pos.y + 30.0f), false);
        frames(frame, body);
        ImGui::GetIO().AddMouseWheelEvent(0.0f, -3.0f);
        frames(frame, body, 2);
        REQUIRE(window->Scroll.y > 0.0f);
        const std::optional<rect> lower = bounds_in(*window->DrawList, grab, column);
        REQUIRE(lower.has_value());
        CHECK(lower->min.y > top->min.y);
    }

    TEST_CASE("menu - a disabled menu opens by neither Down at its title nor Right at its row from the keyboard") {
        kit_test::kit_test_frame frame;
        enable_keyboard();
        main_menu menus;
        const std::function<void()> body = [&] {
            menus.draw();
        };
        const ImGuiContext &context = *ImGui::GetCurrentContext();
        frames(frame, body, 2);

        // The keyboard on the File title with no menu open: Edit opened by the keyboard, then Left.
        ImGui::ActivateItemByID(title_id("Edit"));
        frames(frame, body, 3);
        REQUIRE(shown_window(MENU_WINDOW) != nullptr);
        press(frame, ImGuiKey_LeftArrow, body);
        frames(frame, body, 2);
        REQUIRE(context.NavId == title_id("File"));
        REQUIRE(shown_window(MENU_WINDOW) == nullptr);
        // File becomes disabled where the keyboard rests (ImGui keeps its NavId): Down opens nothing, and its body
        // never runs.
        menus.fileEnabled = false;
        frames(frame, body, 2);
        REQUIRE(context.NavId == title_id("File"));
        const i32 fileBodies = menus.fileBodies;
        press(frame, ImGuiKey_DownArrow, body);
        frames(frame, body, 2);
        CHECK(menus.fileBodies == fileBodies);
        CHECK(shown_window(MENU_WINDOW) == nullptr);

        // The keyboard on the Recent projects row, which becomes disabled: Right opens nothing.
        menus.fileEnabled = true;
        frames(frame, body, 2);
        ImGui::ActivateItemByID(title_id("File"));
        frames(frame, body, 3);
        REQUIRE(shown_window(MENU_WINDOW) != nullptr);
        press(frame, ImGuiKey_DownArrow, body);
        const u32 recent = find(frame, "Recent projects")->id;
        REQUIRE(context.NavId == recent);
        menus.recentEnabled = false;
        frames(frame, body, 2);
        REQUIRE(context.NavId == recent);
        CHECK(find(frame, "Recent projects")->has(item_state_flags::DISABLED));
        const i32 recentBodies = menus.recentBodies;
        press(frame, ImGuiKey_RightArrow, body);
        frames(frame, body, 2);
        CHECK(menus.recentBodies == recentBodies);
        CHECK(shown_window(SUBMENU_WINDOW) == nullptr);
    }

    TEST_CASE("popup_list - opened again after it scrolled, it starts at its first row, which has the focus") {
        kit_test::kit_test_frame frame;
        enable_keyboard();
        std::vector<std::string> texts = {};
        for (i32 index = 0; index < 30; ++index) {
            texts.push_back("Row " + std::to_string(index));
        }
        list_fixture list;
        for (const std::string &text : texts) {
            list.rows.push_back(list_row{.text = text});
        }
        const std::function<void()> body = [&] {
            list.draw();
        };
        frames(frame, body, 2);
        click(frame, list.anchor.centre(), body);
        frames(frame, body, 2);
        const ImGuiWindow *window = popup_window(kit_id("pins"));
        REQUIRE(window != nullptr);
        wheel_to_end(frame, *window, math::vec2(window->Pos.x + 20.0f, window->Pos.y + 30.0f), body);
        REQUIRE(window->Scroll.y > 0.0f);
        press(frame, ImGuiKey_Escape, body);
        frames(frame, body);
        REQUIRE_FALSE(list.listOpen);

        click(frame, list.anchor.centre(), body);
        frames(frame, body, 2);
        window = popup_window(kit_id("pins"));
        REQUIRE(window != nullptr);
        CHECK(window->Scroll.y == 0.0f);
        const std::vector<record_item> rows = list_rows(frame);
        REQUIRE_FALSE(rows.empty());
        CHECK(frame.kit().record().text_of(rows[0]) == "Row 0");
        CHECK(ImGui::GetCurrentContext()->NavId == rows[0].id);
        press(frame, ImGuiKey_Enter, body);
        REQUIRE(list.chosen.has_value());
        CHECK(*list.chosen == 0);
    }

    TEST_CASE("modal_dialog - one that grows stays where it is until its buttons would leave the screen") {
        constexpr f32 SCREEN = 480.0f;
        kit_test::kit_test_frame frame(math::vec2(800.0f, SCREEN));
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        const rect opener = rect::at(math::vec2(20.0f, 20.0f), math::vec2(100.0f, 26.0f));
        for (const bool prompt : {false, true}) {
            CAPTURE(prompt);
            i32 lines = 2;
            const std::function<void()> body = [&] {
                if (button("open", {.label = "Open"}, opener)) {
                    open_popup("growing");
                }
                modal_dialog dialog("growing", {.title = "Growing", .prompt = prompt});
                if (!dialog.open()) {
                    return;
                }
                for (i32 line = 0; line < lines; ++line) {
                    label({.text = "A line of the dialog's body"});
                }
                if (dialog.buttons({.confirm = "Create", .cancel = "Cancel"}) != dialog_choice::NONE) {
                    dialog.close();
                }
            };
            frames(frame, body, 2);
            click(frame, opener.centre(), body);
            frames(frame, body, 6);
            const ImGuiWindow *window = popup_window(kit_id("growing"));
            REQUIRE(window != nullptr);
            const auto foot = [&] { return window->Pos.y + window->Size.y; };
            const f32 top = window->Pos.y;
            CHECK(std::abs(top - (SCREEN - foot())) <= 1.0f);
            lines = 4;
            frames(frame, body, 3);
            CHECK(window->Pos.y == top);
            CHECK(foot() < SCREEN);
            // It is in its place in the very frame it has grown.
            lines = 13;
            for (int drawn = 0; drawn < 4; ++drawn) {
                frames(frame, body, 1);
                CHECK(foot() <= SCREEN);
            }
            CHECK(window->Pos.y < top);
            CHECK(window->Pos.y >= 0.0f);
            const record_item *cancel = find(frame, "cancel");
            REQUIRE(cancel != nullptr);
            CHECK(cancel->bounds.max.y < SCREEN);
            const f32 lifted = window->Pos.y;
            lines = 3;
            frames(frame, body, 3);
            CHECK(window->Pos.y == lifted);
            press(frame, ImGuiKey_Escape, body);
            frames(frame, body, 2);
            REQUIRE(find(frame, "cancel") == nullptr);
        }
    }

    TEST_CASE("modal_dialog and popup_menu - an auto-sized popup narrows again when its content does, while open") {
        kit_test::kit_test_frame frame;
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);

        // The dialog: as wide as a long body, then back to its least width with a short one.
        dialog_fixture dialog;
        const std::function<void()> dialogBody = [&] {
            dialog.draw();
        };
        open_dialog(frame, dialogBody);
        const std::string shortText = dialog.text;
        dialog.text = std::string(80, 'w');
        frames(frame, dialogBody, 3);
        const ImGuiWindow *window = popup_window(kit_id("unsaved"));
        REQUIRE(window != nullptr);
        CHECK(window->Size.x == doctest::Approx(80.0f * 7.2f + 24.0f));
        dialog.text = shortText;
        frames(frame, dialogBody, 3);
        REQUIRE(dialog.dialogOpen);
        CHECK(window->Size.x == DIALOG_MIN_WIDTH);
        press(frame, ImGuiKey_Escape, dialogBody);

        // A popup menu whose item's label shortens while it is open.
        const rect anchor = rect::at(math::vec2(100.0f, 100.0f), math::vec2(60.0f, 26.0f));
        std::string itemLabel(40, 'w');
        const std::function<void()> menuBody = [&] {
            if (button("layout", {.label = "Layout"}, anchor)) {
                open_popup("layouts");
            }
            if (const popup_menu menu("layouts"); menu.open()) {
                (void) menu_item("item", {.label = itemLabel});
            }
        };
        frames(frame, menuBody, 2);
        click(frame, anchor.centre(), menuBody);
        frames(frame, menuBody, 2);
        const ImGuiWindow *menuWindow = popup_window(kit_id("layouts"));
        REQUIRE(menuWindow != nullptr);
        const token_set &tokens = frame.kit().tokens();
        const f32 padding = popup_px(POPUP_PADDING, tokens) * 2.0f;
        CHECK(menuWindow->Size.x == std::ceil(menu_row_width(40.0f * 7.2f, 0.0f, {}, tokens)) + padding);
        itemLabel = "w";
        frames(frame, menuBody, 3);
        // As narrow as its anchor now, the least a popup menu takes.
        CHECK(menuWindow->Size.x == anchor.width());
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("popup_list - search keeps None first and returns the original index of a matching parent") {
        kit_test::kit_test_frame frame;
        enable_keyboard();
        list_fixture list;
        popup_list_search search = {};
        list.props.search = &search;
        list.props.keepFirst = true;
        list.rows = {
          list_row{.text = "None"},
          list_row{.text = "Wheel", .detail = "Front"},
          list_row{.text = "Wheel", .detail = "Rear"},
        };
        const std::function<void()> body = [&] { list.draw(); };
        frames(frame, body, 2);
        click(frame, list.anchor.centre(), body);
        frames(frame, body, 2);
        REQUIRE(list_rows(frame).size() == 3);
        ImGui::GetIO().AddInputCharactersUTF8("rear");
        frames(frame, body, 2);
        REQUIRE(search.text == "rear");
        const auto rows = list_rows(frame);
        REQUIRE(rows.size() == 2);
        CHECK(frame.kit().record().text_of(rows.front()).find("None") != std::string_view::npos);
        click(frame, rows.back().bounds.centre(), body);
        CHECK(list.chosen == 2);
        CHECK(list.choices == 1);
    }

    TEST_CASE("popup_list - Enter in a search skips None and disabled matches, Down still chooses a row") {
        kit_test::kit_test_frame frame;
        enable_keyboard();
        list_fixture list;
        popup_list_search search = {};
        list.props.search = &search;
        list.props.keepFirst = true;
        list.rows = {
          list_row{.text = "None"},
          list_row{.text = "Door", .enabled = false},
          list_row{.text = "Door", .detail = "Entry"},
          list_row{.text = "Door", .detail = "Exit"},
        };
        const std::function<void()> body = [&] { list.draw(); };
        frames(frame, body, 2);
        click(frame, list.anchor.centre(), body);
        frames(frame, body, 2);
        SUBCASE("no match leaves the list open") {
            ImGui::GetIO().AddInputCharactersUTF8("window");
            frames(frame, body, 2);
            press(frame, ImGuiKey_Enter, body);
            CHECK(list.listOpen);
            CHECK_FALSE(list.chosen.has_value());
        }
        SUBCASE("the first enabled match") {
            ImGui::GetIO().AddInputCharactersUTF8("door");
            frames(frame, body, 2);
            press(frame, ImGuiKey_Enter, body);
            CHECK(list.chosen == 2);
            CHECK(list.choices == 1);
            CHECK_FALSE(list.listOpen);
        }
        SUBCASE("explicit navigation can choose None") {
            press(frame, ImGuiKey_DownArrow, body);
            frames(frame, body, 2);
            REQUIRE_FALSE(list_rows(frame).empty());
            CHECK(ImGui::GetCurrentContext()->NavId == list_rows(frame).front().id);
            press(frame, ImGuiKey_Enter, body);
            CHECK(list.chosen == 0);
            CHECK(list.choices == 1);
        }
    }

    TEST_CASE("popup_list - a search measures only on opening and stays above the scrolling rows") {
        struct list_metrics final : text_metrics {
            fixed_text_metrics base{};
            mutable usize tails = 0;

            math::vec2 measure(type_role role, std::string_view text) const override {
                if (text == "Door at End") {
                    ++tails;
                }
                return base.measure(role, text);
            }
        };
        list_metrics metrics = {};
        kit_test::kit_test_frame frame;
        frame.kit().set_metrics(&metrics);
        enable_keyboard();
        list_fixture list;
        popup_list_search search = {};
        list.props.search = &search;
        list.props.visibleRows = 5;
        list.rows.assign(1000, list_row{.text = "Door"});
        list.rows.back().text = "Door at End";
        const std::function<void()> body = [&] { list.draw(); };
        frames(frame, body, 2);
        click(frame, list.anchor.centre(), body);
        frames(frame, body, 2);
        REQUIRE(metrics.tails > 0);
        metrics.tails = 0;
        ImGui::GetIO().AddInputCharactersUTF8("door");
        frames(frame, body, 4);
        REQUIRE(search.text == "door");
        CHECK(metrics.tails == 0);
        CONJURE_CHECK_NO_ALLOCATIONS((void) frame.frame(body));
        {
            kit_test::kit_probe_scope probe;
            frames(frame, body);
            CHECK(probe.kit_items() > 0);
            CHECK(probe.stock_items() == 0);
        }
        const auto field = [&] {
            for (const auto &item : frame.kit().record().items()) {
                if (item.kind == widget_kind::SEARCH_FIELD) {
                    return item.bounds;
                }
            }
            FAIL("search field not shown");
            return rect{};
        };
        const auto start = field();
        const auto rows = list_rows(frame);
        REQUIRE_FALSE(rows.empty());
        CHECK(rows.size() < 12);
        const auto *popup = popup_window(kit_id("pins"));
        REQUIRE(popup != nullptr);
        REQUIRE(popup->DC.ChildWindows.Size == 1);
        const auto &child = *popup->DC.ChildWindows[0];
        wheel_to_end(frame, child, rows.front().bounds.centre(), body);
        REQUIRE(child.Scroll.y > 0.0f);
        CHECK(popup->Scroll.y == 0.0f);
        CHECK(field().min.y == start.min.y);
        REQUIRE_FALSE(list_rows(frame).empty());
        CHECK(list_rows(frame).front().id != rows.front().id);
        ImGui::GetIO().AddInputCharactersUTF8(" at end");
        frames(frame, body, 3);
        const auto filtered = list_rows(frame);
        REQUIRE(filtered.size() == 1);
        CHECK(child.Scroll.y == 0.0f);
        click(frame, filtered.front().bounds.centre(), body);
        CHECK(list.chosen == 999);
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("popup_list - a disabled row dims its detail with its text, one disabled look") {
        kit_test::kit_test_frame frame;
        load_fonts(frame);
        const rect anchor = rect::at(math::vec2(200.0f, 60.0f), math::vec2(110.0f, 26.0f));
        const std::array<list_row, 1> rows = {
            list_row{.text = "Player > Transform > position", .detail = "(1.00, 2.00, 0.00)"},
        };
        bool disabled = false;
        const std::function<void()> body = [&] {
            if (button("pill", {.label = "Persist 1"}, anchor)) {
                open_popup("pins");
            }
            const disabled_scope off(disabled);
            (void) popup_list("pins", rows, {.anchor = anchor});
        };
        frames(frame, body, 2);
        click(frame, anchor.centre(), body);
        frame.set_mouse(AWAY, false);
        frames(frame, body, 2);
        const ImGuiWindow *window = popup_window(kit_id("pins"));
        REQUIRE(window != nullptr);
        const token_set &tokens = frame.kit().tokens();
        const ImU32 muted = packed_colour(tokens.colour(colour_token::MUTED));
        const ImU32 dimmed = packed_colour(tokens.colour(colour_token::DISABLED_TEXT));
        REQUIRE(muted != dimmed);
        std::vector<record_item> drawn = list_rows(frame);
        REQUIRE(drawn.size() == 1);
        const list_row_parts parts = arrange_list_row(rows[0], drawn[0].bounds, frame.kit().metrics(), tokens);
        CHECK(first_vertex_in(*window->DrawList, muted, parts.detail) >= 0);

        disabled = true;
        frames(frame, body, 2);
        drawn = list_rows(frame);
        REQUIRE(drawn.size() == 1);
        CHECK(drawn[0].has(item_state_flags::DISABLED));
        CHECK(drawn[0].text == colour_token::DISABLED_TEXT);
        CHECK(first_vertex_in(*window->DrawList, muted, drawn[0].bounds) < 0);
        CHECK(first_vertex_in(*window->DrawList, dimmed, parts.detail) >= 0);
    }

    TEST_CASE("popup_list - a row with enabled false is drawn disabled, takes no hover and is never chosen, while its "
      "neighbours are") {
        kit_test::kit_test_frame frame;
        enable_keyboard();
        list_fixture list;
        list.rows = {list_row{.text = "One"}, list_row{.text = "Two", .enabled = false}, list_row{.text = "Three"}};
        const std::function<void()> body = [&] {
            list.draw();
        };
        const auto open = [&] {
            frame.set_mouse(AWAY, false);
            frames(frame, body, 2);
            click(frame, list.anchor.centre(), body);
            frames(frame, body, 2);
            REQUIRE(list.listOpen);
            REQUIRE(list_rows(frame).size() == 3);
        };
        open();
        // Only the row not enabled is disabled: DISABLED_TEXT on the clear fill, also under the pointer.
        std::vector<record_item> rows = list_rows(frame);
        for (usize index = 0; index < rows.size(); ++index) {
            CAPTURE(index);
            CHECK(rows[index].has(item_state_flags::DISABLED) == (index == 1));
            CHECK(rows[index].text == (index == 1 ? colour_token::DISABLED_TEXT : colour_token::BODY_TEXT));
        }
        const math::vec2 second = rows[1].bounds.centre();
        frame.set_mouse(second, false);
        frames(frame, body, 2);
        CHECK(list_rows(frame)[1].fill == colour_token::CLEAR);
        CHECK_FALSE(list_rows(frame)[1].has(item_state_flags::HOVERED));
        // Neither a click nor ImGui's activation chooses it, and the list stays open.
        click(frame, second, body);
        CHECK_FALSE(list.chosen.has_value());
        CHECK(list.listOpen);
        ImGui::ActivateItemByID(list_rows(frame)[1].id);
        frames(frame, body, 2);
        CHECK_FALSE(list.chosen.has_value());
        CHECK(list.listOpen);
        // Its neighbour is chosen by a click, which closes the list.
        click(frame, list_rows(frame)[2].bounds.centre(), body);
        REQUIRE(list.chosen.has_value());
        CHECK(*list.chosen == 2);
        CHECK(list.choices == 1);
        frames(frame, body);
        CHECK_FALSE(list.listOpen);

        // The keyboard starts on the first row and Down passes over the disabled one to the next enabled row, Up back
        // over it to the first: Enter never chooses it.
        list.chosen.reset();
        open();
        const ImGuiContext &context = *ImGui::GetCurrentContext();
        CHECK(context.NavId == list_rows(frame)[0].id);
        press(frame, ImGuiKey_DownArrow, body);
        CHECK(context.NavId == list_rows(frame)[2].id);
        press(frame, ImGuiKey_UpArrow, body);
        CHECK(context.NavId == list_rows(frame)[0].id);
        press(frame, ImGuiKey_DownArrow, body);
        CHECK(context.NavId == list_rows(frame)[2].id);
        press(frame, ImGuiKey_Enter, body);
        REQUIRE(list.chosen.has_value());
        CHECK(*list.chosen == 2);
        frames(frame, body);
        CHECK_FALSE(list.listOpen);

        // A list whose rows are all enabled records no disabled row.
        list.rows[1].enabled = true;
        open();
        for (const record_item &row : list_rows(frame)) {
            CAPTURE(frame.kit().record().text_of(row));
            CHECK_FALSE(row.has(item_state_flags::DISABLED));
        }
    }

    TEST_CASE("popup_list - a disabled current row is scrolled into view without the selected accent or the keyboard "
      "focus, which starts on the enabled row nearest it, in view") {
        kit_test::kit_test_frame frame;
        enable_keyboard();
        constexpr usize SELECTED = 15;
        std::vector<std::string> texts = {};
        for (usize index = 0; index < 20; ++index) {
            texts.push_back("Row " + std::to_string(index));
        }
        list_fixture list;
        for (const std::string &text : texts) {
            list.rows.push_back(list_row{.text = text});
        }
        list.rows[SELECTED].enabled = false;
        list.props.selected = SELECTED;
        // The row the keyboard starts on: the one before the current row, or the one after while that is nearer.
        usize focusRow = SELECTED - 1;
        SUBCASE("the row before it is enabled: the keyboard starts there") {}
        SUBCASE("the row before it is disabled too: the keyboard starts on the row after it, which is nearer") {
            list.rows[SELECTED - 1].enabled = false;
            focusRow = SELECTED + 1;
        }
        CAPTURE(focusRow);
        const std::function<void()> body = [&] {
            list.draw();
        };
        frame.set_mouse(AWAY, false);
        frames(frame, body, 2);
        click(frame, list.anchor.centre(), body);
        frame.set_mouse(AWAY, false);
        frames(frame, body, 2);
        REQUIRE(list.listOpen);
        const ImGuiWindow *window = popup_window(kit_id("pins"));
        REQUIRE(window != nullptr);
        const auto in_view = [&](const record_item &row) {
            return row.bounds.min.y >= window->InnerClipRect.Min.y && row.bounds.max.y <= window->InnerClipRect.Max.y;
        };
        const auto row_named = [&](std::string_view text) {
            std::optional<record_item> found = std::nullopt;
            for (const record_item &row : list_rows(frame)) {
                if (frame.kit().record().text_of(row) == text) {
                    found = row;
                }
            }
            return found;
        };
        // In view, but disabled: neither the selected fill nor its ink, and the focus is elsewhere.
        const std::optional<record_item> current = row_named(texts[SELECTED]);
        REQUIRE(current.has_value());
        CHECK(in_view(*current));
        CHECK(current->has(item_state_flags::DISABLED));
        CHECK(current->fill != colour_token::ACCENT_SOFT);
        CHECK(current->fill == colour_token::CLEAR);
        CHECK(current->text == colour_token::DISABLED_TEXT);
        CHECK(ImGui::GetCurrentContext()->NavId != current->id);
        // The keyboard is on the enabled row nearest it, in view too, never on the first row, out of view.
        const std::optional<record_item> focused = row_named(texts[focusRow]);
        REQUIRE(focused.has_value());
        CHECK(in_view(*focused));
        CHECK_FALSE(focused->has(item_state_flags::DISABLED));
        CHECK(ImGui::GetCurrentContext()->NavId == focused->id);
        CHECK_FALSE(row_named(texts[0]).has_value());
        // Enter right after opening chooses that row, never the disabled current one.
        press(frame, ImGuiKey_Enter, body);
        REQUIRE(list.chosen.has_value());
        CHECK(*list.chosen == focusRow);
    }

    TEST_CASE("popup_list - a disabled current row half the visible rows or more from every enabled row never scrolls "
      "the keyboard's row out of view, on a first opening or a later one") {
        kit_test::kit_test_frame frame;
        enable_keyboard();
        constexpr usize SELECTED = 15;
        std::vector<std::string> texts = {};
        for (usize index = 0; index < 40; ++index) {
            texts.push_back("Row " + std::to_string(index));
        }
        list_fixture list;
        for (const std::string &text : texts) {
            list.rows.push_back(list_row{.text = text});
        }
        list.props.selected = SELECTED;
        REQUIRE(list.props.visibleRows == 12);
        // The enabled row nearest the current one, 8 rows from it: more than the 6 the two can be apart and both show.
        usize focusRow = 0;
        SUBCASE("the keyboard's row is before the current one, which a first opening would centre") {
            for (usize index = 8; index < texts.size(); ++index) {
                list.rows[index].enabled = false;
            }
            focusRow = 7;
        }
        SUBCASE("the keyboard's row is after the current one") {
            for (usize index = 6; index < 23; ++index) {
                list.rows[index].enabled = false;
            }
            focusRow = 23;
        }
        CAPTURE(focusRow);
        const std::function<void()> body = [&] {
            list.draw();
        };
        for (usize opening = 0; opening < 2; ++opening) {
            CAPTURE(opening);
            frame.set_mouse(AWAY, false);
            frames(frame, body, 2);
            click(frame, list.anchor.centre(), body);
            frame.set_mouse(AWAY, false);
            frames(frame, body, 2);
            REQUIRE(list.listOpen);
            const ImGuiWindow *window = popup_window(kit_id("pins"));
            REQUIRE(window != nullptr);
            std::optional<record_item> focused = std::nullopt;
            for (const record_item &row : list_rows(frame)) {
                if (frame.kit().record().text_of(row) == texts[focusRow]) {
                    focused = row;
                }
            }
            REQUIRE(focused.has_value());
            CHECK(focused->bounds.min.y >= window->InnerClipRect.Min.y);
            CHECK(focused->bounds.max.y <= window->InnerClipRect.Max.y);
            CHECK(ImGui::GetCurrentContext()->NavId == focused->id);
            if (opening == 0) {
                press(frame, ImGuiKey_Escape, body);
                frames(frame, body, 2);
                REQUIRE_FALSE(list.listOpen);
            }
        }
        // Enter chooses the row in view.
        press(frame, ImGuiKey_Enter, body);
        REQUIRE(list.chosen.has_value());
        CHECK(*list.chosen == focusRow);
    }

    TEST_CASE("menu - grows at most MENU_MAX_WIDTH: a longer label ends in an ellipsis, its shortcut kept whole") {
        kit_test::kit_test_frame frame;
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        const token_set &tokens = frame.kit().tokens();
        const std::string longLabel(120, 'w');
        bool shortOnly = false;
        const std::function<void()> body = [&] {
            const menu_bar bar;
            if (!bar.open()) {
                return;
            }
            if (const menu file("File", {.label = "File"}); file.open()) {
                (void) menu_item("short", {.label = "Short"});
                if (!shortOnly) {
                    (void) menu_item("long", {.label = longLabel, .shortcut = "Ctrl+L"});
                }
            }
        };
        open_file_menu(frame, body);
        frames(frame, body, 2);
        const ImGuiWindow *popup = shown_window(MENU_WINDOW);
        REQUIRE(popup != nullptr);
        const f32 widest = popup_px(MENU_MAX_WIDTH, tokens);
        CHECK(popup->Size.x == widest);
        // Every row spans the menu's content width, no wider: the long one is cut there.
        const f32 content = widest - popup_px(POPUP_PADDING, tokens) * 2.0f;
        const record_item *longRow = find(frame, "long");
        const record_item *shortRow = find(frame, "short");
        REQUIRE(longRow != nullptr);
        REQUIRE(shortRow != nullptr);
        CHECK(longRow->bounds.width() == content);
        CHECK(shortRow->bounds.width() == content);
        CHECK(longRow->bounds.max.x <= popup->Pos.x + popup->Size.x);
        // The label is recorded whole and drawn cut; the shortcut keeps its place at the row's end.
        CHECK(text_of(frame, "long").starts_with(longLabel));
        const f32 shortcut = metrics.measure(type_role::CONTROL, "Ctrl+L").x;
        const menu_row_parts parts = arrange_menu_row(longRow->bounds, shortcut, {}, tokens);
        CHECK(parts.shortcut.width() == doctest::Approx(shortcut));
        CHECK(parts.label.width() < metrics.measure(type_role::CONTROL, longLabel).x);
        // Without the long row the menu narrows again: the cap is a limit, not a width.
        shortOnly = true;
        frames(frame, body, 3);
        popup = shown_window(MENU_WINDOW);
        REQUIRE(popup != nullptr);
        CHECK(popup->Size.x < widest);
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("popup_menu - an opener wider than MENU_MAX_WIDTH widens it, a context menu stays within the cap") {
        kit_test::kit_test_frame frame;
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        const token_set &tokens = frame.kit().tokens();
        const rect anchor = rect::at(math::vec2(10.0f, 40.0f), math::vec2(600.0f, 26.0f));
        const std::string longLabel(120, 'w');
        const std::function<void()> body = [&] {
            if (button("wide", {.label = "Wide"}, anchor)) {
                open_popup("wide_menu");
            }
            if (const popup_menu wide("wide_menu", {.anchor = anchor}); wide.open()) {
                (void) menu_item("item", {.label = longLabel});
            }
        };
        frames(frame, body, 2);
        click(frame, anchor.centre(), body);
        frames(frame, body, 2);
        const ImGuiWindow *popup = popup_window(kit_id("wide_menu"));
        REQUIRE(popup != nullptr);
        CHECK(popup->Size.x == 600.0f);
        const record_item *item = find(frame, "item");
        REQUIRE(item != nullptr);
        CHECK(item->bounds.width() == 600.0f - popup_px(POPUP_PADDING, tokens) * 2.0f);
        press(frame, ImGuiKey_Escape, body);

        // A context menu has no opener: the cap alone.
        const std::function<void()> context = [&] {
            (void) button("target", {.label = "Target"}, rect::at(math::vec2(40.0f, 200.0f), math::vec2(90.0f, 26.0f)));
            if (const context_menu menu("target_menu"); menu.open()) {
                (void) menu_item("item", {.label = longLabel});
            }
        };
        frames(frame, context, 2);
        right_click(frame, math::vec2(60.0f, 210.0f), context);
        frames(frame, context, 2);
        popup = popup_window(kit_id("target_menu"));
        REQUIRE(popup != nullptr);
        CHECK(popup->Size.x == popup_px(MENU_MAX_WIDTH, tokens));
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("tooltip - the popup surface inside the popup edge, as every popup of the kit") {
        kit_test::kit_test_frame frame;
        const std::function<void()> body = [&] {
            show_tooltip(HINT);
        };
        for (const std::string_view name : kit_test::builtin_theme_names()) {
            CAPTURE(name);
            frame.kit().apply_theme(kit_test::builtin(name));
            const token_set &tokens = frame.kit().tokens();
            frames(frame, body, 2);
            const ImGuiWindow *tip = tooltip_window();
            REQUIRE(tip != nullptr);
            CHECK(kit_test::count_vertices(*tip->DrawList, tokens.colour(colour_token::POPUP)) > 0);
            CHECK(kit_test::count_vertices(*tip->DrawList, tokens.colour(colour_token::POPUP_LINE)) > 0);
            // Head was the stock popup fill before; High contrast's popup surface is its head's #0d0d0d.
            if (tokens.colour(colour_token::HEAD) != tokens.colour(colour_token::POPUP)) {
                CHECK(kit_test::count_vertices(*tip->DrawList, tokens.colour(colour_token::HEAD)) == 0);
            }
        }
        frame.kit().apply_theme(kit_test::builtin("Midnight"));
    }

    TEST_CASE("close_popup - closes its key's popup at this level, and nothing for another key or an empty one") {
        kit_test::kit_test_frame frame;
        list_fixture list;
        list.rows = {list_row{.text = "One"}};
        std::string_view closing = {};
        const std::function<void()> body = [&] {
            list.draw();
            close_popup(closing);
            list.listOpen = is_popup_open("pins");
        };
        frames(frame, body, 2);
        // Nothing is open: nothing happens.
        closing = "pins";
        frames(frame, body);
        CHECK_FALSE(list.listOpen);
        closing = {};
        click(frame, list.anchor.centre(), body);
        frames(frame, body);
        REQUIRE(list.listOpen);
        // Another key, an empty one: the list stays.
        closing = "other";
        frames(frame, body, 2);
        CHECK(list.listOpen);
        closing = {};
        frames(frame, body);
        CHECK(list.listOpen);
        // Its own key closes it, without a choice, and the focus goes back to the window under it.
        closing = "pins";
        frames(frame, body);
        CHECK_FALSE(list.listOpen);
        CHECK_FALSE(list.chosen.has_value());
        frames(frame, body);
        CHECK(popup_window(kit_id("pins")) == nullptr);
        CHECK(ImGui::GetCurrentContext()->NavWindow == ImGui::FindWindowByName("Kit"));
    }

    TEST_CASE("regression - phase3a polish-2 polish-3 a user theme's popups are edged in POPUP_LINE, never line2") {
        // A user theme whose line2 is its panel's colour: line2 would not show around a popup, so the edge is the
        // POPUP_LINE derived away from it (3.16.12). The built-in themes' POPUP_LINE is their line2, which cannot tell.
        kit_test::kit_test_frame frame;
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        theme flat = kit_test::builtin("Midnight");
        flat.colours.line2 = flat.colours.panel;
        frame.kit().apply_theme(flat);
        const token_set &tokens = frame.kit().tokens();
        const theme_colour edge = tokens.colour(colour_token::POPUP_LINE);
        const theme_colour line2 = tokens.colour(colour_token::LINE2);
        REQUIRE(edge != line2);

        // The tooltip: ImGui edges it in the pushed Border.
        const std::function<void()> tip = [] {
            show_tooltip(HINT);
        };
        frames(frame, tip, 2);
        const ImGuiWindow *tooltip = tooltip_window();
        REQUIRE(tooltip != nullptr);
        CHECK(kit_test::count_vertices(*tooltip->DrawList, edge) > 0);
        CHECK(kit_test::count_vertices(*tooltip->DrawList, line2) == 0);
        frames(frame, [] {}, 2);

        // A menu: the kit's popup chrome.
        main_menu menus;
        const std::function<void()> menuBody = [&] {
            menus.draw();
        };
        open_file_menu(frame, menuBody);
        const ImGuiWindow *menu = shown_window(MENU_WINDOW);
        REQUIRE(menu != nullptr);
        CHECK(kit_test::count_vertices(*menu->DrawList, edge) > 0);
        CHECK(kit_test::count_vertices(*menu->DrawList, line2) == 0);
        press(frame, ImGuiKey_Escape, menuBody);
        frames(frame, [] {}, 2);

        // A popup list: the same chrome.
        list_fixture list;
        list.rows = {list_row{.text = "Player > Transform > position"}, list_row{.text = "Enemy"}};
        const std::function<void()> listBody = [&] {
            list.draw();
        };
        frames(frame, listBody, 2);
        click(frame, list.anchor.centre(), listBody);
        frames(frame, listBody, 2);
        const ImGuiWindow *pins = popup_window(kit_id("pins"));
        REQUIRE(pins != nullptr);
        CHECK(kit_test::count_vertices(*pins->DrawList, edge) > 0);
        CHECK(kit_test::count_vertices(*pins->DrawList, line2) == 0);
        press(frame, ImGuiKey_Escape, listBody);
        frames(frame, [] {}, 2);

        // A dialog: its edge (its title row's rule stays line2, the dialog's fill is the panel).
        dialog_fixture dialog;
        const std::function<void()> dialogBody = [&] {
            dialog.draw();
        };
        open_dialog(frame, dialogBody);
        const ImGuiWindow *unsaved = popup_window(kit_id("unsaved"));
        REQUIRE(unsaved != nullptr);
        CHECK(kit_test::count_vertices(*unsaved->DrawList, edge) > 0);
        // The header band covers the popup chrome's top edge: the dialog strokes its edge again over it, so the last
        // colour drawn on the top edge (a stroke's points lie at its corners' arcs) is the edge's, its fringe faded.
        const rect area = bounds_of(*unsaved);
        ImU32 lastOnTop = 0;
        for (const ImDrawVert &vertex : unsaved->DrawList->VtxBuffer) {
            const bool onTop = vertex.pos.y >= area.min.y - 1.0f && vertex.pos.y <= area.min.y + 1.5f;
            const bool across = vertex.pos.x >= area.min.x + 1.0f && vertex.pos.x <= area.max.x - 1.0f;
            if (onTop && across) {
                lastOnTop = vertex.col;
            }
        }
        constexpr ImU32 RGB = 0x00FFFFFFu;
        CHECK((lastOnTop & RGB) == (IM_COL32(edge.r, edge.g, edge.b, edge.a) & RGB));
        press(frame, ImGuiKey_Escape, dialogBody);
        frame.kit().apply_theme(kit_test::builtin("Midnight"));
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("regression - phase3a views-12 a long tooltip wraps inside the display, its text recorded whole") {
        kit_test::kit_test_frame frame(math::vec2(800.0f, 600.0f));
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        const token_set &tokens = frame.kit().tokens();
        const f32 padding = tokens.px(metric::PAD_SEARCH) * 2.0f;
        const f32 lineHeight = metrics.measure(type_role::CAPTION, "").y;
        std::string text = {};
        for (i32 index = 0; index < 60; ++index) {
            text += index == 0 ? "" : " ";
            text += "payload" + std::to_string(index);
        }
        const std::function<void()> body = [&] {
            show_tooltip(text);
        };

        // Several hundred characters: lines of at most TOOLTIP_MAX_WIDTH, inside the display, the text whole.
        frames(frame, body, 2);
        const ImGuiWindow *tip = tooltip_window();
        REQUIRE(tip != nullptr);
        CHECK(tip->Size.x <= popup_px(TOOLTIP_MAX_WIDTH, tokens) + padding + 2.0f);
        CHECK(tip->Pos.x >= 0.0f);
        CHECK(tip->Pos.x + tip->Size.x <= 800.0f);
        const record_item *whole = label_with(frame, text);
        REQUIRE(whole != nullptr);
        CHECK(whole->bounds.height() > lineHeight * 3.0f);
        CHECK(whole->bounds.width() <= popup_px(TOOLTIP_MAX_WIDTH, tokens));

        // One word wider than a line breaks between its characters.
        text = std::string(200, 'w');
        frames(frame, body, 2);
        tip = tooltip_window();
        REQUIRE(tip != nullptr);
        CHECK(tip->Size.x <= popup_px(TOOLTIP_MAX_WIDTH, tokens) + padding + 2.0f);
        whole = label_with(frame, text);
        REQUIRE(whole != nullptr);
        CHECK(whole->bounds.height() >= lineHeight * 2.0f);

        // A text of several lines shows each on its own, a short one unwrapped.
        text = "NullReferenceException\n  at Board.Reveal()";
        frames(frame, body, 2);
        whole = label_with(frame, text);
        REQUIRE(whole != nullptr);
        CHECK(whole->bounds.height() == doctest::Approx(lineHeight * 2.0f));
        text = "Short";
        frames(frame, body, 2);
        whole = label_with(frame, text);
        REQUIRE(whole != nullptr);
        CHECK(whole->bounds.height() == doctest::Approx(lineHeight));
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("regression - phase3a views-12 on a display narrower than a tooltip runs, the display bounds it") {
        kit_test::kit_test_frame frame(math::vec2(300.0f, 300.0f));
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        const std::string text(120, 'w');
        const std::function<void()> body = [&] {
            show_tooltip(text);
        };
        frames(frame, body, 2);
        const ImGuiWindow *tip = tooltip_window();
        REQUIRE(tip != nullptr);
        CHECK(tip->Size.x <= 300.0f + 2.0f);
        const record_item *whole = label_with(frame, text);
        REQUIRE(whole != nullptr);
        CHECK(whole->bounds.width() <= 300.0f - frame.kit().tokens().px(metric::PAD_SEARCH) * 2.0f);
        frame.kit().set_metrics(nullptr);
    }
}

// The real-window run: tooltips on the pointer, or the keyboard after a deliberate dwell, never as a popup closes

TEST_SUITE("editor/kit/popups") {
    TEST_CASE("regression - phase5 real window a focused item's tooltip waits for a navigation key and a dwell") {
        // The real-window run: with ImGui's keyboard cursor showing, the focused item showed its tooltip 0.4 s after
        // the focus landed, however it landed: Duplicate's covered the Theme editor's list as the editor opened from
        // a menu, and the console's Info dropdown's covered its first line after a menu closed. The keyboard's focus
        // shows a tooltip only once a navigation key moved it there and it rested KEYBOARD_TOOLTIP_DELAY.
        kit_test::kit_test_frame frame;
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        enable_keyboard();
        constexpr std::array<std::string_view, 3> KEYS = {"first", "second", "third"};
        constexpr std::array<std::string_view, 3> TIPS = {"The first", "The second", "The third"};
        const std::function<void()> body = [&] {
            for (usize index = 0; index < KEYS.size(); ++index) {
                const rect area = rect::at(math::vec2(100.0f, 100.0f + 40.0f * static_cast<f32>(index)),
                  math::vec2(120.0f, 26.0f));
                (void) button(KEYS[index], {.label = KEYS[index]}, area);
                (void) tooltip(TIPS[index]);
            }
        };
        frame.set_mouse(math::vec2(700.0f, 500.0f), false);
        frames(frame, body, 3);
        const auto tip_shows = [&](usize index) {
            return label_with(frame, TIPS[index]) != nullptr;
        };
        // The focus put on the first button with ImGui's cursor showing, as a window that opens takes it: no key
        // moved it, so no tooltip, however long it rests (ImGui alone showed it after 0.4 s).
        ImGuiContext &context = *ImGui::GetCurrentContext();
        ImGui::SetFocusID(kit_id(KEYS[0]), ImGui::FindWindowByName("Kit"));
        context.NavCursorVisible = true;
        context.NavHighlightItemUnderNav = true;
        frames(frame, body, 120);
        REQUIRE(context.NavId == kit_id(KEYS[0]));
        CHECK_FALSE(tip_shows(0));
        // Down moves it to the second: past ImGui's 0.4 s, not yet the kit's dwell, nothing; past the dwell, its
        // tooltip.
        press(frame, ImGuiKey_DownArrow, body);
        frames(frame, body, 2);
        REQUIRE(context.NavId == kit_id(KEYS[1]));
        frames(frame, body, static_cast<i32>(60.0 * KEYBOARD_TOOLTIP_DELAY) - 20);
        CHECK_FALSE(tip_shows(1));
        frames(frame, body, 30);
        CHECK(tip_shows(1));
        CHECK_FALSE(tip_shows(0));
        // A popup closing gives the focus back where it was: no tooltip there until a key moves the focus again.
        bool opening = true;
        const std::function<void()> withMenu = [&] {
            body();
            if (opening) {
                open_popup("menu");
                opening = false;
            }
            const popup_menu menu("menu", {.anchor = rect::at(math::vec2(300.0f, 100.0f), math::vec2(80.0f, 26.0f))});
            if (menu.open()) {
                (void) menu_item("item", {.label = "Item"});
            }
        };
        frames(frame, withMenu, 3);
        REQUIRE(context.OpenPopupStack.Size == 1);
        press(frame, ImGuiKey_Escape, withMenu);
        frames(frame, withMenu, 2);
        REQUIRE(context.OpenPopupStack.Size == 0);
        frames(frame, withMenu, 120);
        CHECK_FALSE(tip_shows(0));
        CHECK_FALSE(tip_shows(1));
        CHECK_FALSE(tip_shows(2));
        press(frame, ImGuiKey_DownArrow, withMenu);
        frames(frame, withMenu, static_cast<i32>(60.0 * KEYBOARD_TOOLTIP_DELAY) + 10);
        const bool shownAfterKey = tip_shows(0) || tip_shows(1) || tip_shows(2);
        CHECK(shownAfterKey);
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("regression - phase5 real window the pointer left resting as a popup closes shows no tooltip") {
        // A popup that closes leaves the pointer where it was: the item under it shows its tooltip only once the
        // pointer moves, never right after the popup went.
        kit_test::kit_test_frame frame;
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        enable_keyboard();
        const rect area = rect::at(math::vec2(100.0f, 100.0f), math::vec2(120.0f, 26.0f));
        bool shown = false;
        bool opening = false;
        const std::function<void()> body = [&] {
            (void) button("opener", {.label = "Opener"}, area);
            shown = tooltip(HINT);
            if (opening) {
                open_popup("menu");
                opening = false;
            }
            const popup_menu menu("menu", {.anchor = rect::at(math::vec2(300.0f, 100.0f), math::vec2(80.0f, 26.0f))});
            if (menu.open()) {
                (void) menu_item("item", {.label = "Item"});
            }
        };
        frame.set_mouse(area.centre(), false);
        frames(frame, body, 40);
        // Resting on the button, its tooltip shows (the pointer path is unchanged).
        REQUIRE(shown);
        opening = true;
        frames(frame, body, 3);
        REQUIRE(ImGui::GetCurrentContext()->OpenPopupStack.Size == 1);
        CHECK_FALSE(shown);
        press(frame, ImGuiKey_Escape, body);
        frames(frame, body, 2);
        REQUIRE(ImGui::GetCurrentContext()->OpenPopupStack.Size == 0);
        // The pointer has not moved since: nothing, however long it rests.
        frames(frame, body, 120);
        CHECK_FALSE(shown);
        CHECK(label_with(frame, HINT) == nullptr);
        // Moved, it shows again after ImGui's delay.
        frame.set_mouse(area.centre() + math::vec2(2.0f, 0.0f), false);
        frames(frame, body, 40);
        CHECK(shown);
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("regression - prelanding kit-4 Tab, Home, End and Page keys move the focus: a tooltip after the dwell") {
        // The review: only an arrow key's move was tested. Tab, Home, End, PageUp and PageDown move the keyboard's
        // focus deliberately too: the item they move it to shows its tooltip once the focus rested
        // KEYBOARD_TOOLTIP_DELAY.
        kit_test::kit_test_frame frame;
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        enable_keyboard();
        constexpr std::array<std::string_view, 3> KEYS = {"first", "second", "third"};
        constexpr std::array<std::string_view, 3> TIPS = {"The first", "The second", "The third"};
        const std::function<void()> body = [&] {
            for (usize index = 0; index < KEYS.size(); ++index) {
                const rect area = rect::at(math::vec2(100.0f, 100.0f + 40.0f * static_cast<f32>(index)),
                  math::vec2(120.0f, 26.0f));
                (void) button(KEYS[index], {.label = KEYS[index]}, area);
                (void) tooltip(TIPS[index]);
            }
        };
        frame.set_mouse(math::vec2(700.0f, 500.0f), false);
        frames(frame, body, 3);
        const auto tip_shows = [&](usize index) {
            return label_with(frame, TIPS[index]) != nullptr;
        };
        ImGuiContext &context = *ImGui::GetCurrentContext();
        ImGui::SetFocusID(kit_id(KEYS[0]), ImGui::FindWindowByName("Kit"));
        context.NavCursorVisible = true;
        context.NavHighlightItemUnderNav = true;
        frames(frame, body, 90);
        REQUIRE(context.NavId == kit_id(KEYS[0]));
        CHECK_FALSE(tip_shows(0));
        const i32 dwell = static_cast<i32>(60.0 * KEYBOARD_TOOLTIP_DELAY) + 10;
        // Each key moves the focus to an item, whose tooltip shows after the dwell and not before.
        struct move {
            ImGuiKey key = ImGuiKey_Tab;
            usize to = 0;
        };
        const std::array<move, 4> moves = {{
            {ImGuiKey_Tab, 1},
            {ImGuiKey_End, 2},
            {ImGuiKey_Home, 0},
            {ImGuiKey_PageDown, 2},
        }};
        for (const move &each : moves) {
            CAPTURE(ImGui::GetKeyName(each.key));
            press(frame, each.key, body);
            frames(frame, body, 2);
            REQUIRE(context.NavId == kit_id(KEYS[each.to]));
            CHECK_FALSE(tip_shows(each.to));
            frames(frame, body, dwell);
            CHECK(tip_shows(each.to));
        }
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("regression - prelanding kit-4 Tab out of a field being typed in moves the focus deliberately too") {
        // The review: nothing tested Tab out of a text field being typed in, which the tooltip rule's frame window was
        // written for. Its focus move lands in the frame after the key, as an arrow's does, and counts as the key's.
        kit_test::kit_test_frame frame;
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        enable_keyboard();
        std::string name = "Board";
        const rect fieldArea = rect::at(math::vec2(100.0f, 100.0f), math::vec2(160.0f, 22.0f));
        const rect buttonArea = rect::at(math::vec2(100.0f, 140.0f), math::vec2(120.0f, 26.0f));
        const std::function<void()> body = [&] {
            (void) text_field("name", name, {}, fieldArea);
            (void) button("next", {.label = "Next"}, buttonArea);
            (void) tooltip(HINT);
        };
        frames(frame, body, 3);
        // Typing in the field (a click puts its caret there), then the pointer away.
        click(frame, fieldArea.centre(), body);
        frame.set_mouse(math::vec2(700.0f, 500.0f), false);
        frames(frame, body, 2);
        ImGuiContext &context = *ImGui::GetCurrentContext();
        REQUIRE(context.ActiveId != 0);
        press(frame, ImGuiKey_Tab, body);
        frames(frame, body, 3);
        REQUIRE(context.NavId == kit_id("next"));
        context.NavCursorVisible = true;
        context.NavHighlightItemUnderNav = true;
        frames(frame, body, static_cast<i32>(60.0 * KEYBOARD_TOOLTIP_DELAY) + 10);
        CHECK(label_with(frame, HINT) != nullptr);
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("regression - prelanding kit-4 a focus put by code frames after a navigation key is not the key's move") {
        // The tooltip rule counts a focus move as a key's only within a frame or two of it (Tab out of a field lands
        // as soon as an arrow's, measured above): a focus code puts on an item later (a window that opens takes it)
        // shows no keyboard tooltip, however long it rests.
        kit_test::kit_test_frame frame;
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        enable_keyboard();
        constexpr std::array<std::string_view, 2> KEYS = {"first", "second"};
        constexpr std::array<std::string_view, 2> TIPS = {"The first", "The second"};
        const std::function<void()> body = [&] {
            for (usize index = 0; index < KEYS.size(); ++index) {
                const rect area = rect::at(math::vec2(100.0f, 100.0f + 40.0f * static_cast<f32>(index)),
                  math::vec2(120.0f, 26.0f));
                (void) button(KEYS[index], {.label = KEYS[index]}, area);
                (void) tooltip(TIPS[index]);
            }
        };
        frame.set_mouse(math::vec2(700.0f, 500.0f), false);
        frames(frame, body, 3);
        ImGuiContext &context = *ImGui::GetCurrentContext();
        ImGui::SetFocusID(kit_id(KEYS[1]), ImGui::FindWindowByName("Kit"));
        context.NavCursorVisible = true;
        context.NavHighlightItemUnderNav = true;
        frames(frame, body, 3);
        // Down on the last item moves nothing; three frames later code puts the focus on the first.
        press(frame, ImGuiKey_DownArrow, body);
        frames(frame, body, 2);
        REQUIRE(context.NavId == kit_id(KEYS[1]));
        ImGui::SetFocusID(kit_id(KEYS[0]), ImGui::FindWindowByName("Kit"));
        context.NavCursorVisible = true;
        context.NavHighlightItemUnderNav = true;
        frames(frame, body, static_cast<i32>(60.0 * KEYBOARD_TOOLTIP_DELAY) + 30);
        REQUIRE(context.NavId == kit_id(KEYS[0]));
        CHECK(label_with(frame, TIPS[0]) == nullptr);
        // An arrow that moves it there shows it after the dwell.
        press(frame, ImGuiKey_DownArrow, body);
        press(frame, ImGuiKey_UpArrow, body);
        frames(frame, body, static_cast<i32>(60.0 * KEYBOARD_TOOLTIP_DELAY) + 10);
        REQUIRE(context.NavId == kit_id(KEYS[0]));
        CHECK(label_with(frame, TIPS[0]) != nullptr);
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("regression - prelanding kit-4 no row, tree or tile hint shows where a closing popup left the pointer") {
        // The review: the property row's hint, a tree row's trailing hint and a grid tile's hint went through the
        // tooltip rule untested. Each shows while the pointer rests on it; none right after a popup closed with the
        // pointer resting there, until the pointer moves.
        kit_test::kit_test_frame frame(math::vec2(800.0f, 600.0f));
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        enable_keyboard();
        constexpr std::string_view ROW_HINT = "Metres per second";
        constexpr std::string_view TREE_HINT = "Pinned: kept when play stops";
        constexpr std::string_view TILE_HINT = "assets://tiles/grass";
        f64 speed = 4.0;
        bool opening = false;
        const std::array<tree_row, 1> rows = {
            tree_row{.name = "Cell", .badge = "2 pinned", .hint = TREE_HINT, .changed = true},
        };
        const std::function<void()> body = [&] {
            {
                property_grid grid("inspector", {.width = 340.0f});
                property_section section(grid, "mover", {.title = "Mover"});
                if (section.open()) {
                    const property_row row(section, "speed", {.label = "Speed", .hint = ROW_HINT});
                    (void) number_field("value", speed);
                }
            }
            {
                tree_view tree("tree", {.rows = rows.size(), .size = math::vec2(262.0f, 100.0f)});
                while (tree.step()) {
                    for (usize index = tree.first(); index < tree.last(); ++index) {
                        tree.row(index, rows[index]);
                    }
                }
            }
            {
                grid_view tiles("tiles", {.tiles = 1, .size = math::vec2(262.0f, 200.0f)});
                while (tiles.step()) {
                    for (usize index = tiles.first(); index < tiles.last(); ++index) {
                        tiles.tile(index, {.caption = "Grass", .icon = "component.sprite", .hint = TILE_HINT});
                    }
                }
            }
            if (opening) {
                open_popup("menu");
                opening = false;
            }
            const popup_menu menu("menu", {.anchor = rect::at(math::vec2(600.0f, 500.0f), math::vec2(80.0f, 26.0f))});
            if (menu.open()) {
                (void) menu_item("item", {.label = "Item"});
            }
        };
        frames(frame, body, 3);
        const auto first_of = [&](widget_kind kind) -> const record_item * {
            for (const record_item &item : frame.kit().record().items()) {
                if (item.kind == kind) {
                    return &item;
                }
            }
            return nullptr;
        };
        const record_item *value = first_of(widget_kind::NUMBER_FIELD);
        const record_item *treeRow = first_of(widget_kind::TREE_ROW);
        const record_item *tile = first_of(widget_kind::GRID_TILE);
        REQUIRE(value != nullptr);
        REQUIRE(treeRow != nullptr);
        REQUIRE(tile != nullptr);
        // The record changes every frame: the places are kept, not the items.
        const math::vec2 valueAt = value->bounds.centre();
        const math::vec2 tileAt = tile->bounds.centre();
        const tree_row_parts parts = arrange_tree_row(rows[0], treeRow->bounds, metrics, frame.kit().tokens());
        struct place {
            std::string_view hint = {};
            math::vec2 at = math::vec2(0.0f);
        };
        const std::array<place, 3> places = {{
            {ROW_HINT, valueAt},
            {TREE_HINT, parts.badge.centre()},
            {TILE_HINT, tileAt},
        }};
        for (const place &each : places) {
            CAPTURE(each.hint);
            // Resting on it, its hint shows.
            frame.set_mouse(each.at, false);
            frames(frame, body, 40);
            CHECK(label_with(frame, each.hint) != nullptr);
            // A popup opens and closes with Escape while the pointer stays: no hint, however long it rests.
            opening = true;
            frames(frame, body, 3);
            REQUIRE(ImGui::GetCurrentContext()->OpenPopupStack.Size == 1);
            press(frame, ImGuiKey_Escape, body);
            frames(frame, body, 2);
            REQUIRE(ImGui::GetCurrentContext()->OpenPopupStack.Size == 0);
            frames(frame, body, 120);
            CHECK(label_with(frame, each.hint) == nullptr);
            // Moved, it shows again after ImGui's delay.
            frame.set_mouse(each.at + math::vec2(1.0f, 0.0f), false);
            frames(frame, body, 40);
            CHECK(label_with(frame, each.hint) != nullptr);
        }
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("regression - prelanding kit-6 tooltip_due is the tooltip rule for a widget that shows its own") {
        // The review: the catalogue told a widget that shows its own tooltip to call show_tooltip on its hover alone,
        // bypassing the rule. kit::tooltip_due is the rule, public: true once the pointer rested, false right after a
        // popup closed with the pointer resting, true again once it moves; false without a kit context.
        CHECK_FALSE(tooltip_due());
        kit_test::kit_test_frame frame;
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        enable_keyboard();
        const rect area = rect::at(math::vec2(100.0f, 100.0f), math::vec2(120.0f, 26.0f));
        bool due = false;
        bool opening = false;
        const std::function<void()> body = [&] {
            (void) button("own", {.label = "Own"}, area);
            due = tooltip_due();
            if (due) {
                show_tooltip(HINT);
            }
            if (opening) {
                open_popup("menu");
                opening = false;
            }
            const popup_menu menu("menu", {.anchor = rect::at(math::vec2(300.0f, 100.0f), math::vec2(80.0f, 26.0f))});
            if (menu.open()) {
                (void) menu_item("item", {.label = "Item"});
            }
        };
        frame.set_mouse(math::vec2(700.0f, 500.0f), false);
        frames(frame, body, 3);
        CHECK_FALSE(due);
        frame.set_mouse(area.centre(), false);
        frames(frame, body, 40);
        CHECK(due);
        CHECK(label_with(frame, HINT) != nullptr);
        opening = true;
        frames(frame, body, 3);
        press(frame, ImGuiKey_Escape, body);
        frames(frame, body, 120);
        CHECK_FALSE(due);
        frame.set_mouse(area.centre() + math::vec2(2.0f, 0.0f), false);
        frames(frame, body, 40);
        CHECK(due);
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("regression - real-window v13-3: a control held down shows no tooltip, nor where the press left it") {
        // The real window: a clear checkbox held down showed its tooltip ("Show the entities' bounds") after about a
        // second, ImGui's delay running on while the button was down. A press asks for no explanation: nothing while
        // a control is held, by the pointer or by the keyboard, and nothing where a press left the pointer resting
        // until it moves.
        kit_test::kit_test_frame frame;
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        enable_keyboard();
        const rect before = rect::at(math::vec2(100.0f, 60.0f), math::vec2(120.0f, 26.0f));
        const rect area = rect::at(math::vec2(100.0f, 100.0f), math::vec2(120.0f, 26.0f));
        bool checked = false;
        bool shown = false;
        const std::function<void()> body = [&] {
            (void) button("before", {.label = "Before"}, before);
            if (checkbox("bounds", {.label = "Bounds", .checked = checked}, area)) {
                checked = !checked;
            }
            shown = tooltip(HINT);
        };
        frame.set_mouse(area.centre(), false);
        frames(frame, body, 3);
        // Held down by the pointer far past ImGui's delay: nothing.
        frame.set_mouse(area.centre(), true);
        frames(frame, body, 120);
        CHECK_FALSE(shown);
        CHECK(label_with(frame, HINT) == nullptr);
        // Let go where it was pressed: the press turned the box on, and the pointer resting there shows nothing.
        frame.set_mouse(area.centre(), false);
        frames(frame, body, 120);
        CHECK(checked);
        CHECK_FALSE(shown);
        // Moved, the tooltip shows after ImGui's delay, as over any widget.
        frame.set_mouse(area.centre() + math::vec2(2.0f, 0.0f), false);
        frames(frame, body, 40);
        CHECK(shown);

        // The keyboard: a navigation key moves the focus to the box, whose tooltip shows after the dwell; held down
        // by Space it shows none.
        frame.set_mouse(math::vec2(700.0f, 500.0f), false);
        frames(frame, body, 3);
        ImGuiContext &context = *ImGui::GetCurrentContext();
        ImGui::SetFocusID(kit_id("before"), ImGui::FindWindowByName("Kit"));
        context.NavCursorVisible = true;
        context.NavHighlightItemUnderNav = true;
        frames(frame, body, 3);
        REQUIRE(context.NavId == kit_id("before"));
        press(frame, ImGuiKey_DownArrow, body);
        frames(frame, body, static_cast<i32>(60.0 * KEYBOARD_TOOLTIP_DELAY) + 10);
        REQUIRE(context.NavId == kit_id("bounds"));
        REQUIRE(shown);
        kit_test::key(ImGuiKey_Space, true);
        frames(frame, body, 120);
        REQUIRE(context.ActiveId == kit_id("bounds"));
        CHECK_FALSE(shown);
        CHECK(label_with(frame, HINT) == nullptr);
        kit_test::key(ImGuiKey_Space, false);
        frames(frame, body, 2);
        CHECK_FALSE(checked);
        frame.kit().set_metrics(nullptr);
    }
}
