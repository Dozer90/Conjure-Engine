#include "conjure/testing/doctest.h"

#include "conjure/testing/allocation_scope.h"
#include "conjure/testing/assert_capture.h"
#include "conjure/testing/soft_raster.h"

#include "kit/support/kit_test_support.h"
#include "kit/text/bundled_font_support.h"
#include "ui/draw_test_support.h"

#include "editor/kit/edit_session.h"
#include "editor/kit/typography.h"
#include "editor/kit/view_frame.h"

#include "conjure/core/log.h"
#include "conjure/core/math.h"
#include "conjure/core/types.h"
#include "conjure/editor/kit/controls.h"
#include "conjure/editor/kit/fields.h"
#include "conjure/editor/kit/kit_context.h"
#include "conjure/editor/kit/layout.h"
#include "conjure/editor/kit/paint.h"
#include "conjure/editor/kit/record.h"
#include "conjure/editor/kit/tokens.h"
#include "conjure/editor/kit/views.h"
#include "conjure/editor/kit/widget.h"
#include "conjure/editor/theme.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <array>
#include <cfloat>
#include <cmath>
#include <filesystem>
#include <functional>
#include <limits>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// views.h (docs/design/04b_editor_widget_kit.md 3.16.5): the pure layout of tree rows, log lines, table columns and the
// empty state; the tree view's rows, selection, keyboard, drag and drop, rename and budget; the list view's log lines
// (follow, the cut message's tooltip) and history entries; the table view's header (sort, resize) and rows; the empty
// state; and that every one is drawn by the kit alone (zero canary vertices and zero stock items in every built-in
// theme at 100 and 150 %) and allocates nothing in steady frames.

using namespace conjure;
using namespace conjure::editor;
using namespace conjure::editor::kit;

namespace {
    constexpr std::array<f32, 2> SCALES = {1.0f, 1.5f};

    // A display wide enough for the mockup's Persist table (946 px, the bottom dock's left half).
    constexpr math::vec2 TABLE_DISPLAY = math::vec2(1000.0f, 600.0f);

    // A display wide enough for that table at 150 % (1419 px).
    constexpr math::vec2 WIDE_DISPLAY = math::vec2(1500.0f, 600.0f);

    // Every row name a synthetic tree uses: views of any size draw the same texts, so their frames compare exactly.
    constexpr std::array<std::string_view, 4> NAMES = {"Cell", "Board", "Camera", "GameState"};

    // What a table row with a payload shows at the pointer while it is carried (the asset's path beside its uuid).
    constexpr std::array<std::string_view, 4> DRAG_LABELS = {
        "assets://cell", "assets://board", "assets://camera", "assets://game_state",
    };

    /*-----------------------------------------------------------------------*/
    // Frames, input and windows

    void frames(kit_test::kit_test_frame &frame, const std::function<void()> &body, i32 count = 1) {
        for (i32 index = 0; index < count; ++index) {
            (void) frame.frame(body);
        }
    }

    /// <summary>
    /// Lets ImGui's double-click time pass (20 frames at 1/60 s), so the next click is a single one.
    /// </summary>
    void wait(kit_test::kit_test_frame &frame, const std::function<void()> &body) {
        frames(frame, body, 20);
    }

    /// <summary>
    /// A left click at 'at': the pointer moves there, the button goes down in one frame and up in the next.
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
    /// A click with a modifier held (ImGuiMod_Ctrl, ImGuiMod_Shift or both).
    /// </summary>
    void click_with(
      kit_test::kit_test_frame &frame,
      const math::vec2 &at,
      ImGuiKeyChord modifiers,
      const std::function<void()> &body
    ) {
        if ((modifiers & ImGuiMod_Ctrl) != 0) {
            kit_test::key(ImGuiMod_Ctrl, true);
        }
        if ((modifiers & ImGuiMod_Shift) != 0) {
            kit_test::key(ImGuiMod_Shift, true);
        }
        click(frame, at, body);
        kit_test::key(ImGuiMod_Ctrl, false);
        kit_test::key(ImGuiMod_Shift, false);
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
    /// A key going down in one frame and up in the next, with modifiers held over both.
    /// </summary>
    void press(
      kit_test::kit_test_frame &frame,
      ImGuiKey which,
      const std::function<void()> &body,
      ImGuiKeyChord modifiers = 0
    ) {
        if ((modifiers & ImGuiMod_Shift) != 0) {
            kit_test::key(ImGuiMod_Shift, true);
            frames(frame, body);
        }
        kit_test::key(which, true);
        frames(frame, body);
        kit_test::key(which, false);
        frames(frame, body);
        if ((modifiers & ImGuiMod_Shift) != 0) {
            kit_test::key(ImGuiMod_Shift, false);
            frames(frame, body);
        }
    }

    void enable_keyboard() {
        ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    }

    [[nodiscard]] u32 active_id() {
        return ImGui::GetCurrentContext()->ActiveId;
    }

    /// <summary>
    /// The child window a view keyed 'key' opened in the last frame.
    /// </summary>
    [[nodiscard]] ImGuiWindow *view_window(kit_test::kit_test_frame &frame, std::string_view key) {
        const record_item *item = frame.kit().record().find(key);
        REQUIRE(item != nullptr);
        REQUIRE(item->kind == widget_kind::CONTAINER);
        for (ImGuiWindow *window : ImGui::GetCurrentContext()->Windows) {
            if (window->ChildId == item->id && (window->Flags & ImGuiWindowFlags_ChildWindow) != 0) {
                return window;
            }
        }
        FAIL("the view's window is missing");
        return nullptr;
    }

    /// <summary>
    /// The recorded items of a kind, in submission order.
    /// </summary>
    [[nodiscard]] std::vector<record_item> items_of(kit_test::kit_test_frame &frame, widget_kind kind) {
        std::vector<record_item> found = {};
        for (const record_item &item : frame.kit().record().items()) {
            if (item.kind == kind) {
                found.push_back(item);
            }
        }
        return found;
    }

    /// <summary>
    /// The first recorded item of a kind whose text is 'text' or begins with it and a space.
    /// </summary>
    [[nodiscard]] const record_item *item_with(
      kit_test::kit_test_frame &frame,
      widget_kind kind,
      std::string_view text
    ) {
        for (const record_item &item : frame.kit().record().items()) {
            if (item.kind != kind) {
                continue;
            }
            const std::string_view recorded = frame.kit().record().text_of(item);
            const bool starts = recorded.size() > text.size() && recorded.substr(0, text.size()) == text &&
              recorded[text.size()] == ' ';
            if (recorded == text || starts) {
                return &item;
            }
        }
        return nullptr;
    }

    /// <summary>
    /// The resize grips of a table's header (TABLE_HEADER items keyed "resize"), in submission order.
    /// </summary>
    [[nodiscard]] std::vector<record_item> all_grips(kit_test::kit_test_frame &frame) {
        std::vector<record_item> found = {};
        for (const record_item &item : frame.kit().record().items()) {
            if (item.kind == widget_kind::TABLE_HEADER && frame.kit().record().key_of(item) == "resize") {
                found.push_back(item);
            }
        }
        return found;
    }

    /// <summary>
    /// The column grips of a resizable log list (SEPARATOR items keyed "resize"), in submission order.
    /// </summary>
    [[nodiscard]] std::vector<record_item> log_grips(kit_test::kit_test_frame &frame) {
        std::vector<record_item> found = {};
        for (const record_item &item : frame.kit().record().items()) {
            if (item.kind == widget_kind::SEPARATOR && frame.kit().record().key_of(item) == "resize") {
                found.push_back(item);
            }
        }
        return found;
    }

    /// <summary>
    /// A drag from 'from' by 'by' with the left button: the pointer rests, presses, moves and lets go.
    /// </summary>
    void drag_by(
      kit_test::kit_test_frame &frame,
      const math::vec2 &from,
      const math::vec2 &by,
      const std::function<void()> &body
    ) {
        frame.set_mouse(from, false);
        frames(frame, body, 2);
        frame.set_mouse(from, true);
        frames(frame, body);
        frame.set_mouse(from + by, true);
        frames(frame, body, 2);
        frame.set_mouse(from + by, false);
        frames(frame, body, 2);
    }

    /// <summary>
    /// The left button pressed at 'at' and held there: the pointer rests, presses and stays for two frames.
    /// </summary>
    void hold_at(kit_test::kit_test_frame &frame, const math::vec2 &at, const std::function<void()> &body) {
        frame.set_mouse(at, false);
        frames(frame, body, 2);
        frame.set_mouse(at, true);
        frames(frame, body, 2);
    }

    /// <summary>
    /// The held pointer moved to 'at', for two frames.
    /// </summary>
    void move_held(kit_test::kit_test_frame &frame, const math::vec2 &at, const std::function<void()> &body) {
        frame.set_mouse(at, true);
        frames(frame, body, 2);
    }

    /// <summary>
    /// The left button let go at 'at', for two frames.
    /// </summary>
    void let_go(kit_test::kit_test_frame &frame, const math::vec2 &at, const std::function<void()> &body) {
        frame.set_mouse(at, false);
        frames(frame, body, 2);
    }

    /// <summary>
    /// The cells of a table's header (TABLE_HEADER items not keyed "resize"), in order: for table_fixture, Entity,
    /// Value, Edit (FILL), Changed by and the action column.
    /// </summary>
    [[nodiscard]] std::vector<rect> header_cells(kit_test::kit_test_frame &frame) {
        std::vector<rect> found = {};
        for (const record_item &item : frame.kit().record().items()) {
            if (item.kind == widget_kind::TABLE_HEADER && frame.kit().record().key_of(item) != "resize") {
                found.push_back(item.bounds);
            }
        }
        REQUIRE(found.size() == 5);
        return found;
    }

    /// <summary>
    /// The middle of each grip in 'grips' across, in order.
    /// </summary>
    [[nodiscard]] std::vector<f32> centres_of(const std::vector<record_item> &grips) {
        std::vector<f32> centres = {};
        for (const record_item &grip : grips) {
            centres.push_back(grip.bounds.centre().x);
        }
        return centres;
    }

    /// <summary>
    /// That each grip's middle in 'now' lies within 'tolerance' of the one 'expected' gives.
    /// </summary>
    void check_grips(const std::vector<f32> &now, const std::vector<f32> &expected, f32 tolerance) {
        REQUIRE(now.size() == expected.size());
        for (usize index = 0; index < now.size(); ++index) {
            CAPTURE(index);
            CAPTURE(now[index]);
            CAPTURE(expected[index]);
            CHECK(std::abs(now[index] - expected[index]) <= tolerance);
        }
    }

    /// <summary>
    /// Bakes the bundled fonts, so texts draw glyphs (without fonts the typography draws none).
    /// </summary>
    void load_fonts(kit_test::kit_test_frame &frame) {
        const std::array<std::filesystem::path, 1> folders = {editor_test::bundled_font_folder()};
        CONJURE_REQUIRE_OK(frame.kit().type().try_rebuild(kit_test::builtin("Midnight"), 1.0f, folders));
    }

    [[nodiscard]] math::vec2 centre_of(kit_test::kit_test_frame &frame, widget_kind kind, std::string_view text) {
        const record_item *item = item_with(frame, kind, text);
        REQUIRE(item != nullptr);
        return item->bounds.centre();
    }

    [[nodiscard]] ImU32 packed(const theme_colour &colour) noexcept {
        return IM_COL32(colour.r, colour.g, colour.b, colour.a);
    }

    [[nodiscard]] theme_colour colour_of(kit_test::kit_test_frame &frame, colour_token token) {
        return frame.kit().tokens().colour(token);
    }

    /// <summary>
    /// The colour of the pixel at a point, opaque.
    /// </summary>
    [[nodiscard]] theme_colour pixel_of(const testing::soft_raster &raster, const math::vec2 &at) {
        const core::rgba8 pixel = raster.pixel(static_cast<u32>(at.x), static_cast<u32>(at.y));
        return theme_colour{pixel.r, pixel.g, pixel.b, 255};
    }

    /// <summary>
    /// True when two colours are one within two levels a channel (the rasteriser's fixed-point sampling).
    /// </summary>
    [[nodiscard]] bool same_colour(const theme_colour &left, const theme_colour &right) noexcept {
        constexpr int SLACK = 2;
        return std::abs(left.r - right.r) <= SLACK && std::abs(left.g - right.g) <= SLACK &&
          std::abs(left.b - right.b) <= SLACK;
    }

    /// <summary>
    /// The vertices of a draw list in exactly this colour whose position lies inside 'area' (edges included).
    /// </summary>
    [[nodiscard]] usize vertices_in(const ImDrawList &list, const theme_colour &colour, const rect &area) {
        const ImU32 wanted = packed(colour);
        usize count = 0;
        for (const ImDrawVert &vertex : list.VtxBuffer) {
            const bool across = vertex.pos.x >= area.min.x && vertex.pos.x <= area.max.x;
            const bool down = vertex.pos.y >= area.min.y && vertex.pos.y <= area.max.y;
            if (vertex.col == wanted && across && down) {
                ++count;
            }
        }
        return count;
    }

    /// <summary>
    /// The bounding rectangle of a draw list's vertices in exactly this colour inside 'area'; nullopt when none.
    /// </summary>
    [[nodiscard]] std::optional<rect> bounds_in(const ImDrawList &list, const theme_colour &colour, const rect &area) {
        const ImU32 wanted = packed(colour);
        std::optional<rect> found = std::nullopt;
        for (const ImDrawVert &vertex : list.VtxBuffer) {
            const bool across = vertex.pos.x >= area.min.x && vertex.pos.x <= area.max.x;
            const bool down = vertex.pos.y >= area.min.y && vertex.pos.y <= area.max.y;
            if (vertex.col != wanted || !across || !down) {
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

    /*-----------------------------------------------------------------------*/
    // Fixtures

    /// <summary>
    /// What a tree reported over the frames since the last clear().
    /// </summary>
    struct tree_log {
        std::vector<tree_select> selects = {};
        std::vector<tree_toggle> toggles = {};
        std::vector<usize> opens = {};
        std::vector<usize> activates = {};
        std::vector<usize> contexts = {};
        std::vector<tree_drop> drops = {};
        edit_result rename = {};

        void take(const tree_view_events &events) {
            if (events.select.has_value()) {
                selects.push_back(*events.select);
            }
            if (events.toggle.has_value()) {
                toggles.push_back(*events.toggle);
            }
            if (events.open.has_value()) {
                opens.push_back(*events.open);
            }
            if (events.activate.has_value()) {
                activates.push_back(*events.activate);
            }
            if (events.context.has_value()) {
                contexts.push_back(*events.context);
            }
            if (events.drop.has_value()) {
                drops.push_back(*events.drop);
            }
            rename.started = rename.started || events.rename.started;
            rename.changed = rename.changed || events.rename.changed;
            rename.committed = rename.committed || events.rename.committed;
            rename.cancelled = rename.cancelled || events.rename.cancelled;
        }

        void clear() {
            selects.clear();
            toggles.clear();
            opens.clear();
            activates.clear();
            contexts.clear();
            drops.clear();
            rename = {};
        }
    };

    /// <summary>
    /// A synthetic flat row: one of NAMES, nothing trailing. Rows of any count draw the same texts.
    /// </summary>
    [[nodiscard]] tree_row synthetic_row(usize index) {
        tree_row row = {};
        row.name = NAMES[index % NAMES.size()];
        row.icon = "entity.group";
        return row;
    }

    /// <summary>
    /// A tree over 'rows' (or, with 'count', over that many synthetic rows), with its log, the rows it drew last frame
    /// and the requests to pass to it in the next frame (reveal, rename).
    /// </summary>
    struct tree_fixture {
        std::vector<tree_row> rows = {};
        usize count = 0;                        // synthetic rows when 'rows' is empty
        tree_view_props props = {};
        tree_log log = {};
        std::string renameText = {};
        std::optional<usize> renameRow = std::nullopt;
        std::optional<usize> reveal = std::nullopt;
        std::optional<usize> dragSource = std::nullopt;
        std::optional<u64> dragKey = std::nullopt;
        usize drawn = 0;                        // rows drawn in the last frame
        usize cursor = NO_VIEW_ROW;
        bool renameStart = false;
        bool keyboard = false;
        bool disabled = false;

        [[nodiscard]] usize size() const noexcept {
            return rows.empty() ? count : rows.size();
        }

        void draw() {
            const disabled_scope off(disabled);
            tree_view_props shown = props;
            shown.rows = size();
            tree_view tree("tree", shown);
            if (reveal.has_value()) {
                tree.reveal(*reveal);
                reveal.reset();
            }
            if (renameRow.has_value()) {
                tree.rename(*renameRow, renameText, renameStart);
                renameStart = false;
            }
            drawn = 0;
            while (tree.step()) {
                for (usize index = tree.first(); index < tree.last(); ++index) {
                    tree.row(index, rows.empty() ? synthetic_row(index) : rows[index]);
                    ++drawn;
                }
            }
            log.take(tree.events());
            if (tree.events().rename.committed || tree.events().rename.cancelled) {
                renameRow.reset();
            }
            dragSource = tree.drag_source();
            dragKey = tree.drag_key();
            cursor = tree.cursor();
            keyboard = tree.has_keyboard();
        }
    };

    /// <summary>
    /// The mockup's hierarchy (3.16.3): the scene root, Camera with an entity pin, GameState changed, Board with 64
    /// children and some of its cells, one selected with two pins and a change.
    /// </summary>
    [[nodiscard]] std::vector<tree_row> mockup_rows() {
        std::vector<tree_row> rows = {};
        rows.push_back({
            .name = "grid_sweeper",
            .icon = "entity.scene",
            .hasChildren = true,
            .expanded = true,
            .heading = true,
        });
        rows.push_back({
            .name = "Camera",
            .icon = "entity.camera",
            .badge = "entity",
            .badgeIcon = "persist.pin",
            .parent = 0,
            .depth = 1,
        });
        rows.push_back({.name = "GameState", .icon = "entity.script", .parent = 0, .depth = 1, .changed = true});
        rows.push_back({
            .name = "Board",
            .icon = "entity.group",
            .count = "64",
            .parent = 0,
            .depth = 1,
            .hasChildren = true,
            .expanded = true,
        });
        rows.push_back({.name = "Cell", .icon = "entity.prefab", .parent = 3, .depth = 2});
        rows.push_back({.name = "Cell (1)", .icon = "entity.prefab", .parent = 3, .depth = 2, .changed = true});
        rows.push_back({
            .name = "Cell (19)",
            .icon = "entity.prefab",
            .badge = "2 pinned",
            .parent = 3,
            .depth = 2,
            .selected = true,
            .changed = true,
        });
        rows.push_back({.name = "Cell (20)", .icon = "entity.prefab", .parent = 3, .depth = 2, .hasChildren = true});
        rows.push_back({.name = "Disabled", .icon = "entity.group", .parent = 0, .depth = 1, .dimmed = true});
        return rows;
    }

    /// <summary>
    /// A list of log lines or history entries, with what the last frame pressed.
    /// </summary>
    struct list_fixture {
        std::vector<log_line> lines = {};
        std::vector<history_entry> entries = {};
        list_view_props props = {};
        std::optional<usize> pressed = std::nullopt;
        std::optional<usize> reveal = std::nullopt;
        usize drawn = 0;
        bool atBottom = false;

        void draw() {
            list_view_props shown = props;
            shown.rows = props.look == list_look::LOG ? lines.size() : entries.size();
            list_view list(props.look == list_look::LOG ? "log" : "history", shown);
            if (reveal.has_value()) {
                list.reveal(*reveal);
                reveal.reset();
            }
            atBottom = list.at_bottom();
            drawn = 0;
            while (list.step()) {
                for (usize index = list.first(); index < list.last(); ++index) {
                    if (props.look == list_look::LOG) {
                        if (list.line(index, lines[index])) {
                            pressed = index;
                        }
                    } else if (list.entry(index, entries[index])) {
                        pressed = index;
                    }
                    ++drawn;
                }
            }
        }
    };

    /// <summary>
    /// The Assets list's columns (asset_browser_panel, #538): Name takes what the others leave and asks for 160, Type
    /// and Status give way down to 64.
    /// </summary>
    constexpr std::array<table_column, 3> ASSET_COLUMNS = {{
        {.header = "Name", .track = {slot_kind::FILL, 0.0f, 1.0f}, .least = 160.0f},
        {.header = "Type", .track = {slot_kind::FIXED, 180.0f}, .resizable = true, .least = 64.0f},
        {.header = "Status", .track = {slot_kind::FIXED, 110.0f}, .resizable = true, .least = 64.0f},
    }};

    /// <summary>
    /// The Persist table of the mockup (3.16.3): entity, value, the edit before to now, changed by, and an unpin icon
    /// button, on the template "150 170 1fr 150 26".
    /// </summary>
    struct table_fixture {
        std::array<table_column, 5> columns = {
            table_column{.header = "Entity", .track = {slot_kind::FIXED, 150.0f}, .sortable = true, .resizable = true},
            table_column{.header = "Value", .track = {slot_kind::FIXED, 170.0f}, .sortable = true},
            table_column{.header = "Edit, before to now", .track = {slot_kind::FILL, 0.0f, 1.0f}},
            table_column{.header = "Changed by", .track = {slot_kind::FIXED, 150.0f}, .resizable = true},
            table_column{.header = "", .track = {slot_kind::FIXED, 26.0f}},
        };
        std::string_view key = "pins";
        usize rows = 4;
        usize synthetic = 0;                    // rows beyond the four of the mockup draw this many plain rows
        table_view_props props = {};
        std::optional<usize> pressed = std::nullopt;
        std::optional<usize> unpinned = std::nullopt;
        std::optional<usize> selected = std::nullopt;
        table_sort sort = {};
        usize drawn = 0;
        bool sortChanged = false;
        std::vector<usize> activates = {};
        bool payloads = false;                  // each row carries NAMES[index % 4] (its DRAG_LABELS entry shown)
        bool labelled = true;                   // false: the rows carry a payload without a label
        bool disabled = false;                  // the whole table in a disabled scope

        void draw() {
            const disabled_scope off(disabled);
            table_view_props shown = props;
            shown.columns = columns;
            shown.rows = synthetic > 0 ? synthetic : rows;
            table_view table(key, shown);
            sort = table.sort();
            sortChanged = table.sort_changed();
            drawn = 0;
            while (table.step()) {
                for (usize index = table.first(); index < table.last(); ++index) {
                    table_row_props rowProps = {.selected = selected == index};
                    if (payloads) {
                        rowProps.payload = NAMES[index % NAMES.size()];
                        rowProps.dragLabel = labelled ? DRAG_LABELS[index % DRAG_LABELS.size()] : std::string_view();
                    }
                    const table_row row(table, index, rowProps);
                    if (row.activated()) {
                        activates.push_back(index);
                    }
                    row.text(0, "Cell (19)");
                    row.text(1, "transform.position", type_role::MONO);
                    const std::array<text_run, 3> runs = {
                        text_run{"(-1.5, -0.5, 0)", colour_token::FAINT},
                        text_run{" -> ", colour_token::BODY_TEXT},
                        text_run{"(-1.25, -0.5, 0)", colour_token::PERSIST},
                    };
                    row.runs(2, runs, type_role::LOG);
                    row.text(3, "gizmo drag");
                    const rect action = row.cell(4);
                    const rect button = rect::at(
                      math::vec2(action.min.x, centre_in(action.min.y, action.height(), 20.0f)),
                      math::vec2(20.0f, 20.0f)
                    );
                    if (icon_button("unpin", {.icon = "action.remove", .label = "Unpin"}, button)) {
                        unpinned = index;
                    }
                    if (row.pressed()) {
                        pressed = index;
                    }
                    ++drawn;
                }
            }
        }
    };

    /// <summary>
    /// A resizable log list of two lines, 'width' wide, for the narrowed-log cases below.
    /// </summary>
    [[nodiscard]] list_fixture resizable_log(f32 width) {
        list_fixture list;
        list.props.look = list_look::LOG;
        list.props.size = math::vec2(width, 200.0f);
        list.props.resizable = true;
        list.lines = {
            log_line{"12:02:41.118", "engine", "startup scene 'grid_sweeper.scene.json'", core::log_level::INFO},
            log_line{"12:03:14.508", "audio", "clip 'audio/flag.ogg' not imported yet", core::log_level::WARN},
        };
        return list;
    }

    /// <summary>
    /// The width a log list's message has: what is left of its first line from the category's grip to the padding.
    /// </summary>
    [[nodiscard]] f32 log_message_width(kit_test::kit_test_frame &frame) {
        const std::vector<record_item> rows = items_of(frame, widget_kind::LOG_ROW);
        REQUIRE_FALSE(rows.empty());
        const std::vector<record_item> grips = log_grips(frame);
        REQUIRE(grips.size() == 3);
        return rows[0].bounds.max.x - frame.kit().tokens().px(metric::PAD_CONTROL) - grips[2].bounds.max.x;
    }
}

TEST_SUITE("editor/kit/views") {

    /*=======================================================================*/
    // Pure layout

    TEST_CASE("view_px - a size at 100 % at the tokens' scale, rounded to a whole pixel") {
        token_set tokens = make_token_set(kit_test::builtin("Midnight"));
        CHECK(view_px(VIEW_ROW_INSET, tokens) == 4.0f);
        CHECK(view_px(VIEW_ROW_PADDING, tokens) == 8.0f);
        tokens = make_token_set(kit_test::builtin("Midnight"), 1.5f);
        CHECK(view_px(VIEW_ROW_INSET, tokens) == 6.0f);
        CHECK(view_px(EMPTY_STATE_ICON, tokens) == 36.0f);
        tokens = make_token_set(kit_test::builtin("Midnight"), 1.25f);
        CHECK(view_px(VIEW_ROW_INSET, tokens) == 5.0f);
        CHECK(view_px(VIEW_ROW_PADDING, tokens) == 10.0f);
    }

    TEST_CASE("to_string - select modes, drop places, list looks and sort directions") {
        CHECK(to_string(select_mode::REPLACE) == "replace");
        CHECK(to_string(select_mode::TOGGLE) == "toggle");
        CHECK(to_string(select_mode::RANGE) == "range");
        CHECK(to_string(select_mode::RANGE_ADD) == "range_add");
        CHECK(to_string(select_mode::CLEAR) == "clear");
        CHECK(to_string(static_cast<select_mode>(99)).empty());
        CHECK(to_string(drop_place::BEFORE) == "before");
        CHECK(to_string(drop_place::AFTER) == "after");
        CHECK(to_string(drop_place::INSIDE) == "inside");
        CHECK(to_string(drop_place::END) == "end");
        CHECK(to_string(static_cast<drop_place>(99)).empty());
        CHECK(to_string(list_look::LOG) == "log");
        CHECK(to_string(list_look::HISTORY) == "history");
        CHECK(to_string(static_cast<list_look>(99)).empty());
        CHECK(to_string(sort_direction::NONE) == "none");
        CHECK(to_string(sort_direction::ASCENDING) == "ascending");
        CHECK(to_string(sort_direction::DESCENDING) == "descending");
        CHECK(to_string(static_cast<sort_direction>(99)).empty());
    }

    TEST_CASE("arrange_tree_row - the mockup's hierarchy: fill 4 to 258, chevron at 10, icon at 26, name at 46") {
        const fixed_text_metrics metrics;
        const token_set tokens = make_token_set(kit_test::builtin("Midnight"));
        const rect area = rect::at(math::vec2(0.0f, 100.0f), math::vec2(262.0f, 22.0f));
        // The root: a chevron, the scene icon and its name.
        const tree_row root = {.name = "grid_sweeper", .icon = "entity.scene", .hasChildren = true, .heading = true};
        const tree_row_parts top = arrange_tree_row(root, area, metrics, tokens);
        CHECK(top.fill == rect{math::vec2(4.0f, 100.0f), math::vec2(258.0f, 122.0f)});
        CHECK(top.chevron == rect{math::vec2(10.0f, 100.0f), math::vec2(20.0f, 122.0f)});
        CHECK(top.icon == rect::at(math::vec2(26.0f, 104.0f), math::vec2(14.0f, 14.0f)));
        CHECK(top.name.min.x == 46.0f);
        CHECK(top.name.max.x == 250.0f);
        CHECK(top.badge.empty());
        CHECK(top.dot.empty());
        // A child one level down: no chevron, the space kept; 16 px further in.
        const tree_row child = {.name = "Camera", .icon = "entity.camera", .depth = 1};
        const tree_row_parts camera = arrange_tree_row(child, area, metrics, tokens);
        CHECK(camera.chevron.empty());
        CHECK(camera.icon.min.x == 42.0f);
        CHECK(camera.name.min.x == 62.0f);
        // Two levels down (the cells of the Board).
        const tree_row cell = {.name = "Cell", .icon = "entity.prefab", .depth = 2};
        CHECK(arrange_tree_row(cell, area, metrics, tokens).icon.min.x == 58.0f);
    }

    TEST_CASE("arrange_tree_row - trailing parts from the end: the dot, the count, the badge and its icon") {
        const fixed_text_metrics metrics;      // BODY: 7.2 px a character
        const token_set tokens = make_token_set(kit_test::builtin("Midnight"));
        const rect area = rect::at(math::vec2(0.0f, 0.0f), math::vec2(262.0f, 22.0f));

        // "2 pinned" and the change dot: the dot ends 8 inside the fill, the text 5 before it.
        const tree_row pinned = {
            .name = "Cell (19)",
            .icon = "entity.prefab",
            .badge = "2 pinned",
            .depth = 2,
            .changed = true,
        };
        const tree_row_parts parts = arrange_tree_row(pinned, area, metrics, tokens);
        CHECK(parts.dot == rect::at(math::vec2(244.0f, 8.0f), math::vec2(6.0f, 6.0f)));
        CHECK(parts.badge.max.x == doctest::Approx(239.0f));
        CHECK(parts.badge.width() == doctest::Approx(8.0f * 7.2f));
        CHECK(parts.name.max.x == doctest::Approx(parts.badge.min.x - 6.0f));
        CHECK(parts.count.empty());
        CHECK(parts.badgeIcon.empty());

        // A pin and "entity": the icon 4 before its text, both ending 8 inside the fill.
        const tree_row camera = {.name = "Camera", .badge = "entity", .badgeIcon = "persist.pin", .depth = 1};
        const tree_row_parts pin = arrange_tree_row(camera, area, metrics, tokens);
        CHECK(pin.badge.max.x == 250.0f);
        CHECK(pin.badgeIcon.max.x == doctest::Approx(pin.badge.min.x - 4.0f));
        CHECK(pin.badgeIcon.width() == 11.0f);
        CHECK(pin.badgeIcon.min.y == 5.0f);
        CHECK(pin.icon.empty());
        CHECK(pin.name.min.x == 42.0f);

        // A child count, then a dot after it: a gap of 5 to the dot.
        const tree_row board = {.name = "Board", .count = "64", .depth = 1, .changed = true};
        const tree_row_parts counted = arrange_tree_row(board, area, metrics, tokens);
        CHECK(counted.count.max.x == 239.0f);
        CHECK(counted.count.width() == doctest::Approx(2.0f * 7.2f));

        // A count and a badge: GAP_ROW between them.
        const tree_row both = {.name = "Board", .badge = "entity", .count = "64", .depth = 1};
        const tree_row_parts pair = arrange_tree_row(both, area, metrics, tokens);
        CHECK(pair.count.max.x == 250.0f);
        CHECK(pair.badge.max.x == doctest::Approx(pair.count.min.x - 6.0f));
    }

    TEST_CASE("arrange_tree_row - markers reserve the pin and dot columns, the count left of them, at 100 and 150 %") {
        // editor UX round 2, item 15: in play the Hierarchy keeps a dot column and a pin column on every row, so its
        // pins and dots line up down the tree whatever each row shows.
        const fixed_text_metrics metrics;      // BODY: 7.2 px a character
        const token_set tokens = make_token_set(kit_test::builtin("Midnight"));
        const rect area = rect::at(math::vec2(0.0f, 0.0f), math::vec2(262.0f, 22.0f));

        // From the end (8 inside the fill, at 250): the dot (6), GAP_CHECK (5), the pin (11), GAP_ICON_TEXT (4), the
        // count, kept whether the row is pinned, changed, both or neither.
        const tree_row plain = {.name = "Board", .count = "64", .depth = 1, .markers = true};
        const tree_row_parts reserved = arrange_tree_row(plain, area, metrics, tokens);
        CHECK(reserved.dot == rect::at(math::vec2(244.0f, 8.0f), math::vec2(6.0f, 6.0f)));
        CHECK(reserved.pin.min.x == 228.0f);
        CHECK(reserved.pin.max.x == 239.0f);
        CHECK(reserved.pin.width() == 11.0f);
        CHECK(reserved.pin.height() == 11.0f);
        CHECK(reserved.count.max.x == 224.0f);
        CHECK(reserved.count.width() == doctest::Approx(2.0f * 7.2f));
        CHECK(reserved.name.max.x == doctest::Approx(reserved.count.min.x - 6.0f));
        tree_row marked = plain;
        marked.pinned = true;
        marked.changed = true;
        CHECK(arrange_tree_row(marked, area, metrics, tokens) == reserved);
        marked.changed = false;
        CHECK(arrange_tree_row(marked, area, metrics, tokens) == reserved);

        // No count: the name ends GAP_ROW before the pin's column.
        const tree_row leaf = {.name = "Cell (19)", .depth = 2, .markers = true};
        const tree_row_parts cell = arrange_tree_row(leaf, area, metrics, tokens);
        CHECK(cell.pin == reserved.pin);
        CHECK(cell.name.max.x == 222.0f);
        // The badge (the theme editor's) still comes after the count, GAP_ROW apart.
        const tree_row badged = {.name = "Board", .badge = "entity", .count = "64", .depth = 1, .markers = true};
        const tree_row_parts withBadge = arrange_tree_row(badged, area, metrics, tokens);
        CHECK(withBadge.count.max.x == 224.0f);
        CHECK(withBadge.badge.max.x == doctest::Approx(withBadge.count.min.x - 6.0f));

        // Without markers: a pinned row keeps the dot's column (drawn only when changed) and puts its pin left of it,
        // GAP_CHECK between; a row that is neither pinned nor marked is laid out as before (no pin column).
        const tree_row pinnedOnly = {.name = "Camera", .depth = 1, .pinned = true};
        const tree_row_parts alone = arrange_tree_row(pinnedOnly, area, metrics, tokens);
        CHECK(alone.pin.max.x == 239.0f);
        CHECK(alone.dot == reserved.dot);
        CHECK(alone.name.max.x == 222.0f);
        tree_row pinnedChanged = pinnedOnly;
        pinnedChanged.changed = true;
        const tree_row_parts beside = arrange_tree_row(pinnedChanged, area, metrics, tokens);
        CHECK(beside.dot == rect::at(math::vec2(244.0f, 8.0f), math::vec2(6.0f, 6.0f)));
        CHECK(beside.pin.max.x == 239.0f);
        const tree_row before = {.name = "Board", .count = "64", .depth = 1, .changed = true};
        const tree_row_parts unmarked = arrange_tree_row(before, area, metrics, tokens);
        CHECK(unmarked.pin.empty());
        CHECK(unmarked.count.max.x == 239.0f);

        // At 150 %: fill 6 to 387, the end 12 inside it at 375; the dot 9, GAP_CHECK 8, the pin 17, GAP_ICON_TEXT 6.
        const fixed_text_metrics largeMetrics(0.6f, 1.5f);
        const token_set large = make_token_set(kit_test::builtin("Midnight"), 1.5f);
        const rect wide = rect::at(math::vec2(0.0f, 0.0f), math::vec2(393.0f, 33.0f));
        const tree_row_parts scaled = arrange_tree_row(plain, wide, largeMetrics, large);
        CHECK(scaled.dot.min.x == 366.0f);
        CHECK(scaled.dot.width() == 9.0f);
        CHECK(scaled.pin.min.x == 341.0f);
        CHECK(scaled.pin.max.x == 358.0f);
        CHECK(scaled.count.max.x == 335.0f);
        CHECK(scaled.name.max.x == doctest::Approx(scaled.count.min.x - 9.0f));
    }

    TEST_CASE("arrange_tree_row - at 150 %, and a row too narrow for its parts keeps no negative width") {
        const fixed_text_metrics metrics(0.6f, 1.5f);
        const token_set tokens = make_token_set(kit_test::builtin("Midnight"), 1.5f);
        const rect area = rect::at(math::vec2(0.0f, 0.0f), math::vec2(393.0f, 33.0f));
        const tree_row root = {.name = "grid_sweeper", .icon = "entity.scene", .hasChildren = true};
        const tree_row_parts parts = arrange_tree_row(root, area, metrics, tokens);
        CHECK(parts.fill.min.x == 6.0f);
        CHECK(parts.chevron.min.x == 15.0f);
        CHECK(parts.chevron.width() == 15.0f);
        CHECK(parts.icon.min.x == 39.0f);
        CHECK(parts.icon.width() == 21.0f);
        CHECK(parts.name.min.x == 69.0f);

        const rect narrow = rect::at(math::vec2(0.0f, 0.0f), math::vec2(40.0f, 22.0f));
        const tree_row deep = {
            .name = "Cell",
            .icon = "entity.prefab",
            .badge = "2 pinned",
            .depth = 6,
            .changed = true,
        };
        const tree_row_parts squeezed = arrange_tree_row(deep, narrow, metrics, tokens);
        CHECK(squeezed.name.width() >= 0.0f);
        CHECK(squeezed.fill.width() >= 0.0f);
    }

    TEST_CASE("arrange_log_line - time 12 cells, level 40, category 64, the message the rest, 10 apart") {
        const fixed_text_metrics metrics;       // LOG: 11.5 px, 6.9 px a cell, as the mockup's
        const token_set tokens = make_token_set(kit_test::builtin("Midnight"));
        CHECK(log_time_width(metrics) == doctest::Approx(82.8f));
        const rect area = rect::at(math::vec2(947.0f, 650.0f), math::vec2(653.0f, 19.0f));
        const log_line_columns columns = arrange_log_line(area, true, metrics, tokens);
        CHECK(columns.time.min.x == doctest::Approx(957.0f));
        CHECK(columns.time.width() == doctest::Approx(82.8f));
        CHECK(columns.level.min.x == doctest::Approx(1049.8f));
        CHECK(columns.level.width() == doctest::Approx(40.0f));
        CHECK(columns.category.min.x == doctest::Approx(1099.8f));
        CHECK(columns.category.width() == doctest::Approx(64.0f));
        CHECK(columns.message.min.x == doctest::Approx(1173.8f));
        CHECK(columns.message.max.x == doctest::Approx(1590.0f));
        CHECK(columns.level.min.y == 650.0f);
        CHECK(columns.level.max.y == 669.0f);

        // Without the time column (lines without a time): the level starts after the padding.
        const log_line_columns timeless = arrange_log_line(area, false, metrics, tokens);
        CHECK(timeless.time.empty());
        CHECK(timeless.level.min.x == doctest::Approx(957.0f));
        CHECK(timeless.message.max.x == doctest::Approx(1590.0f));

        // The time column follows the code font's advance, not a fixed width.
        const fixed_text_metrics wide(0.7f);
        CHECK(log_time_width(wide) == doctest::Approx(11.5f * 0.7f * 12.0f));
    }

    TEST_CASE("log_line_width - the columns before the message, the message whole and the padding, in whole pixels") {
        const fixed_text_metrics metrics;       // LOG: 6.9 px a cell
        const token_set tokens = make_token_set(kit_test::builtin("Midnight"));
        // PAD_CONTROL 10, level 40, GAP_LOG 10, category 64, GAP_LOG 10, the message, PAD_CONTROL 10: 144 and 20.7.
        CHECK(log_line_width("abc", false, metrics, tokens) == 165.0f);
        CHECK(log_line_width("", false, metrics, tokens) == 144.0f);
        // The time column and its gap: 82.8 and 10 more.
        CHECK(log_line_width("abc", true, metrics, tokens) == 258.0f);
        // A message of several lines shows its first and the ellipsis (one cell).
        CHECK(log_line_width("abc\ndefghijkl", false, metrics, tokens) == 172.0f);
        CHECK(log_line_width("abc\r\nd", false, metrics, tokens) == 172.0f);
        // A first line longer than the 512 bytes a row draws of it is measured as cut there: 512 cells and the
        // ellipsis, 144 + 513 * 6.9. A cut that would split a character ends before it: 511 bytes, then the ellipsis.
        CHECK(log_line_width(std::string(600, 'a') + "\nrest", false, metrics, tokens) == 3684.0f);
        CHECK(log_line_width(std::string(511, 'a') + "\xC3\xA9" + "\nrest", false, metrics, tokens) == 3677.0f);
        // A single line is never cut: a list as wide as it shows it whole.
        CHECK(log_line_width(std::string(601, 'a'), false, metrics, tokens) == 4291.0f);
        // A row that wide gives the message its whole width, so it is not cut.
        const std::string_view message = "Mover.cs(3,1): ; expected";
        const f32 width = log_line_width(message, false, metrics, tokens);
        const log_line_columns columns = arrange_log_line(
          rect::at(math::vec2(0.0f, 0.0f), math::vec2(width, 19.0f)), false, metrics, tokens
        );
        CHECK_FALSE(cuts_text(metrics.measure(type_role::LOG, message).x, columns.message.width()));
    }

    TEST_CASE("regression - phase3b images-7 a log line's category holds scripting and its level ERROR at 125 %") {
        // The code font's advance is snapped to whole pixels at each size: at 125 % a cell of the 11.5 px LOG role is
        // 9 px, not 8.625, so nine cells ("scripting") take 81 px where the mockup's 64 px scaled give 80.
        const fixed_text_metrics snapped(9.0f / (11.5f * 1.25f), 1.25f);
        const token_set tokens = make_token_set(kit_test::builtin("Midnight"), 1.25f);
        const f32 scripting = snapped.measure(type_role::LOG, "scripting").x;
        REQUIRE(scripting == doctest::Approx(81.0f));
        REQUIRE(view_px(64.0f, tokens) < scripting);
        const rect area = rect::at(math::vec2(0.0f, 0.0f), math::vec2(816.0f, 24.0f));
        const log_line_columns columns = arrange_log_line(area, true, snapped, tokens);
        CHECK(columns.category.width() >= scripting);
        CHECK(columns.level.width() >= snapped.measure(type_role::LOG, "ERROR").x);
        CHECK(columns.level.width() >= view_px(40.0f, tokens));
        CHECK(columns.message.min.x == doctest::Approx(columns.category.max.x + tokens.px(metric::GAP_LOG)));
        // A code font wider still: both columns grow with it, whole pixels.
        const fixed_text_metrics wide(12.0f / (11.5f * 1.25f), 1.25f);
        const log_line_columns wider = arrange_log_line(area, false, wide, tokens);
        CHECK(wider.level.width() == doctest::Approx(60.0f));
        CHECK(wider.category.width() == doctest::Approx(108.0f));
    }

    TEST_CASE("colours_of - a log level's label and message colours") {
        CHECK(colours_of(core::log_level::TRACE) == log_level_colours{colour_token::MUTED, colour_token::MUTED});
        CHECK(colours_of(core::log_level::DEBUG) == log_level_colours{colour_token::MUTED, colour_token::MUTED});
        CHECK(colours_of(core::log_level::INFO) == log_level_colours{colour_token::ACCENT, colour_token::BODY_TEXT});
        CHECK(colours_of(core::log_level::WARN) == log_level_colours{colour_token::PLAY, colour_token::PLAY_TEXT});
        CHECK(colours_of(core::log_level::ERR) == log_level_colours{colour_token::ERR, colour_token::ERR});
        CHECK(colours_of(core::log_level::FATAL) == log_level_colours{colour_token::ERR, colour_token::ERR});
        CHECK(colours_of(core::log_level::OFF) == log_level_colours{colour_token::ACCENT, colour_token::BODY_TEXT});
    }

    TEST_CASE("arrange_columns - the Persist template 150 170 1fr 150 26, gap 10, padding 10, and dragged widths") {
        const token_set tokens = make_token_set(kit_test::builtin("Midnight"));
        const table_fixture fixture;
        // The bottom dock's left half (3.16.3): 946.3 px.
        const row_arrangement placed = arrange_columns(fixture.columns, 0.0f, 946.3f, tokens);
        REQUIRE(placed.count == 5);
        CHECK(placed.box(0) == slot_box{10.0f, 150.0f});
        CHECK(placed.box(1).start == doctest::Approx(170.0f));
        CHECK(placed.box(2).start == doctest::Approx(350.0f));
        CHECK(placed.box(2).extent == doctest::Approx(390.3f));
        CHECK(placed.box(3).start == doctest::Approx(750.3f));
        CHECK(placed.box(4).start == doctest::Approx(910.3f));
        CHECK(placed.box(4).extent == doctest::Approx(26.0f));
        CHECK(placed.overflow == 0.0f);

        // A width the user dragged replaces a fixed column's track; never under TABLE_MIN_COLUMN, never a FILL's.
        const std::array<f32, 5> widths = {200.0f, 4.0f, 500.0f, 0.0f, -3.0f};
        const row_arrangement dragged = arrange_columns(fixture.columns, 0.0f, 946.3f, tokens, widths);
        CHECK(dragged.box(0).extent == doctest::Approx(200.0f));
        CHECK(dragged.box(1).extent == doctest::Approx(TABLE_MIN_COLUMN));
        CHECK(dragged.box(2).extent == doctest::Approx(946.3f - 20.0f - 40.0f - 200.0f - 24.0f - 150.0f - 26.0f));
        CHECK(dragged.box(3).extent == doctest::Approx(150.0f));
        CHECK(dragged.box(4).extent == doctest::Approx(26.0f));

        // At 150 %: every track and gap scaled.
        const token_set larger = make_token_set(kit_test::builtin("Midnight"), 1.5f);
        const row_arrangement scaled = arrange_columns(fixture.columns, 0.0f, 1419.0f, larger);
        CHECK(scaled.box(0) == slot_box{15.0f, 225.0f});
        CHECK(scaled.box(1).start == doctest::Approx(255.0f));
        CHECK(scaled.box(4).extent == doctest::Approx(39.0f));

        // No columns: nothing placed.
        CHECK(arrange_columns({}, 0.0f, 500.0f, tokens).count == 0);
    }

    TEST_CASE("arrange_columns - narrowed after a drag, the dragged columns give back what keeps FILL its least") {
        // #327, a panel narrowed after a drag (review S3): the widths dragged to are kept, but where they would leave a
        // FILL column under its least the dragged columns are placed narrower, each giving back in proportion to what
        // it was widened by, and never narrower than their own track.
        const token_set tokens = make_token_set(kit_test::builtin("Midnight"));
        const table_fixture fixture;
        // Entity dragged to 400 (250 over its 150) and Changed by to 300 (150 over its 150): 956 px of columns, gaps
        // and padding, 9.7 more than 946.3 has. Edit needs 24 more, so they give back 33.7, Entity 250/400 of it.
        const std::array<f32, 5> widths = {400.0f, 0.0f, 0.0f, 300.0f, 0.0f};
        const row_arrangement placed = arrange_columns(fixture.columns, 0.0f, 946.3f, tokens, widths);
        const f32 back = 946.3f - 956.0f - TABLE_MIN_COLUMN;
        CHECK(placed.box(2).extent == doctest::Approx(TABLE_MIN_COLUMN));
        CHECK(placed.box(0).extent == doctest::Approx(400.0f + back * 250.0f / 400.0f));
        CHECK(placed.box(3).extent == doctest::Approx(300.0f + back * 150.0f / 400.0f));
        CHECK(placed.box(1).extent == doctest::Approx(170.0f));
        CHECK(placed.box(4).end() == doctest::Approx(946.3f - 10.0f));
        CHECK(placed.overflow == 0.0f);
        // Wide enough for them, the dragged widths are placed whole: they were kept.
        const row_arrangement wide = arrange_columns(fixture.columns, 0.0f, 1200.0f, tokens, widths);
        CHECK(wide.box(0).extent == doctest::Approx(400.0f));
        CHECK(wide.box(3).extent == doctest::Approx(300.0f));
        CHECK(wide.box(2).extent == doctest::Approx(1200.0f - 956.0f));
        // Too narrow even for the undragged columns, the table is placed as if nothing were dragged wider; a column
        // dragged narrower than its track keeps its width.
        const row_arrangement own = arrange_columns(fixture.columns, 0.0f, 400.0f, tokens);
        const row_arrangement squeezed = arrange_columns(fixture.columns, 0.0f, 400.0f, tokens, widths);
        REQUIRE(squeezed.count == own.count);
        for (usize index = 0; index < own.count; ++index) {
            CHECK(squeezed.box(index).start == doctest::Approx(own.box(index).start));
            CHECK(squeezed.box(index).extent == doctest::Approx(own.box(index).extent));
        }
        CHECK(squeezed.overflow == doctest::Approx(own.overflow));
        const std::array<f32, 5> narrower = {400.0f, 0.0f, 0.0f, 100.0f, 0.0f};
        const row_arrangement mixed = arrange_columns(fixture.columns, 0.0f, 400.0f, tokens, narrower);
        CHECK(mixed.box(0).extent == doctest::Approx(150.0f));
        CHECK(mixed.box(3).extent == doctest::Approx(100.0f));

        // Two FILL columns sharing the free width by weight (1 and 3; least 24 and 40): each keeps its own least, so
        // the dragged column gives back what the lighter one needs, more than the two leasts' sum would ask.
        const std::array<table_column, 3> two = {
            table_column{.header = "Name", .track = {slot_kind::FIXED, 100.0f}, .resizable = true},
            table_column{.header = "Note", .track = {slot_kind::FILL, 0.0f, 1.0f}},
            table_column{.header = "Path", .track = {slot_kind::FILL, 40.0f, 3.0f}},
        };
        const std::array<f32, 1> name = {400.0f};
        const row_arrangement shared = arrange_columns(two, 0.0f, 300.0f, tokens, name);
        CHECK(shared.box(1).extent == doctest::Approx(TABLE_MIN_COLUMN));
        CHECK(shared.box(2).extent >= 40.0f);
        CHECK(shared.box(2).end() == doctest::Approx(290.0f));
        CHECK(shared.box(0).extent == doctest::Approx(300.0f - 20.0f - 20.0f - 4.0f * TABLE_MIN_COLUMN - 40.0f));
    }

    TEST_CASE("fill_least - the most of a FILL column's least, its track's size and TABLE_MIN_COLUMN") {
        const auto least_of = [](f32 track, f32 least) {
            return fill_least(table_column{.header = "Name", .track = {slot_kind::FILL, track, 1.0f}, .least = least});
        };
        CHECK(least_of(0.0f, 0.0f) == TABLE_MIN_COLUMN);
        CHECK(least_of(0.0f, TABLE_MIN_COLUMN - 4.0f) == TABLE_MIN_COLUMN);
        CHECK(least_of(40.0f, 0.0f) == 40.0f);
        CHECK(least_of(40.0f, 30.0f) == 40.0f);
        CHECK(least_of(40.0f, 160.0f) == 160.0f);
    }

    TEST_CASE("arrange_columns - #538 in a narrow table the columns with a least give way, the last one first") {
        // The Assets list: Status gives way before Type, each down to its least, so Name keeps room for its letters.
        struct placed_widths {
            f32 table;
            f32 name;
            f32 type;
            f32 status;
        };
        constexpr std::array<placed_widths, 8> EXPECTED = {{
            {700.0f, 370.0f, 180.0f, 110.0f},   // wide: as without a least
            {490.0f, 160.0f, 180.0f, 110.0f},   // the narrowest that holds every full width
            {460.0f, 160.0f, 180.0f, 80.0f},    // Status gives way alone
            {444.0f, 160.0f, 180.0f, 64.0f},    // Status at its least
            {400.0f, 160.0f, 136.0f, 64.0f},    // then Type
            {328.0f, 160.0f, 64.0f, 64.0f},     // both at their least
            {300.0f, 132.0f, 64.0f, 64.0f},     // narrower than all the leasts: Name goes without
            {190.0f, 22.0f, 64.0f, 64.0f},
        }};
        for (const f32 scale : {1.0f, 1.5f, 2.0f}) {
            CAPTURE(scale);
            const token_set tokens = make_token_set(kit_test::builtin("Midnight"), scale);
            for (const placed_widths &expected : EXPECTED) {
                CAPTURE(expected.table);
                const row_arrangement placed = arrange_columns(ASSET_COLUMNS, 0.0f, expected.table * scale, tokens);
                REQUIRE(placed.count == 3);
                CHECK(std::abs(placed.box(0).extent - expected.name * scale) <= 1.0f);
                CHECK(std::abs(placed.box(1).extent - expected.type * scale) <= 1.0f);
                CHECK(std::abs(placed.box(2).extent - expected.status * scale) <= 1.0f);
                CHECK(placed.box(0).start == doctest::Approx(10.0f * scale));
                CHECK(placed.box(2).end() == doctest::Approx((expected.table - 10.0f) * scale));
                CHECK(placed.overflow == 0.0f);
            }
        }
    }

    TEST_CASE("arrange_columns - #538 a column without a least, or a table without a FILL column, never gives way") {
        const token_set tokens = make_token_set(kit_test::builtin("Midnight"));
        std::array<table_column, 3> columns = ASSET_COLUMNS;
        columns[1].least = 0.0f;
        const row_arrangement placed = arrange_columns(columns, 0.0f, 400.0f, tokens);
        CHECK(placed.box(1).extent == doctest::Approx(180.0f));
        CHECK(placed.box(2).extent == doctest::Approx(64.0f));
        CHECK(placed.box(0).extent == doctest::Approx(116.0f));
        // A least above the column's own width asks for nothing: the column keeps its width.
        columns[1].least = 240.0f;
        CHECK(arrange_columns(columns, 0.0f, 400.0f, tokens).box(1).extent == doctest::Approx(180.0f));
        // A FIT column gives way as a fixed one does.
        columns = ASSET_COLUMNS;
        columns[2].track.kind = slot_kind::FIT;
        CHECK(arrange_columns(columns, 0.0f, 460.0f, tokens).box(2).extent == doctest::Approx(80.0f));
        // Nothing takes the width in a table without a FILL column, so nothing is given.
        const std::array<table_column, 2> fixed = {ASSET_COLUMNS[1], ASSET_COLUMNS[2]};
        const row_arrangement kept = arrange_columns(fixed, 0.0f, 200.0f, tokens);
        CHECK(kept.box(0).extent == doctest::Approx(180.0f));
        CHECK(kept.box(1).extent == doctest::Approx(110.0f));
    }

    TEST_CASE("arrange_columns - #538 dragged widths go back to the columns' own before any column gives way") {
        const token_set tokens = make_token_set(kit_test::builtin("Midnight"));
        // Type dragged 70 wider and Status 40: at 520 they give back 80 of the 110 in proportion, neither under its
        // own width, and Name has its least.
        const std::array<f32, 3> wider = {0.0f, 250.0f, 150.0f};
        const row_arrangement back = arrange_columns(ASSET_COLUMNS, 0.0f, 520.0f, tokens, wider);
        CHECK(back.box(0).extent == doctest::Approx(160.0f));
        CHECK(back.box(1).extent == doctest::Approx(250.0f - 80.0f * 70.0f / 110.0f));
        CHECK(back.box(2).extent == doctest::Approx(150.0f - 80.0f * 40.0f / 110.0f));
        // At 444 both are back at their own, and Status gives way from there.
        const row_arrangement own = arrange_columns(ASSET_COLUMNS, 0.0f, 444.0f, tokens, wider);
        CHECK(own.box(0).extent == doctest::Approx(160.0f));
        CHECK(own.box(1).extent == doctest::Approx(180.0f));
        CHECK(own.box(2).extent == doctest::Approx(64.0f));
        // Dragged narrower than its least, a column stays as it was dragged and the next one gives way.
        const std::array<f32, 3> narrower = {0.0f, 0.0f, 40.0f};
        const row_arrangement kept = arrange_columns(ASSET_COLUMNS, 0.0f, 400.0f, tokens, narrower);
        CHECK(kept.box(0).extent == doctest::Approx(160.0f));
        CHECK(kept.box(1).extent == doctest::Approx(160.0f));
        CHECK(kept.box(2).extent == doctest::Approx(40.0f));
    }

    TEST_CASE("measure and arrange_empty_state - icon, line and action centred, one under the other") {
        const fixed_text_metrics metrics;
        const token_set tokens = make_token_set(kit_test::builtin("Midnight"));
        const empty_state_props props = {.icon = "entity.scene", .text = "No scene open", .action = "Open Scene"};
        const math::vec2 size = measure(props, metrics, tokens);
        const button_props action = {.label = "Open Scene", .height = control_height::SMALL};
        const math::vec2 button = measure(action, metrics, tokens);
        const math::vec2 text = metrics.measure(type_role::BODY, "No scene open");
        CHECK(size.x == doctest::Approx(std::max(button.x, text.x)));
        CHECK(size.y == doctest::Approx(24.0f + 8.0f + text.y + 8.0f + 24.0f));

        const rect area = rect::at(math::vec2(0.0f, 0.0f), math::vec2(262.0f, 300.0f));
        const empty_state_parts parts = arrange_empty_state(props, area, metrics, tokens);
        CHECK(parts.icon.width() == 24.0f);
        CHECK(parts.icon.centre().x == doctest::Approx(131.0f));
        CHECK(parts.text.min.y == doctest::Approx(parts.icon.max.y + 8.0f));
        CHECK(parts.text.centre().x == doctest::Approx(131.0f).epsilon(0.01));
        CHECK(parts.action.min.y == doctest::Approx(parts.text.max.y + 8.0f));
        CHECK(parts.action.height() == 24.0f);
        CHECK(parts.icon.min.y == doctest::Approx(std::floor((300.0f - size.y) * 0.5f)));

        // A line wider than its area wraps in it, its lines centred and the block centred with their height; parts it
        // lacks are empty.
        const empty_state_props line = {.text = "Pin a value, a component or an entity with the dots in the Inspector"};
        const empty_state_parts narrow = arrange_empty_state(line, area, metrics, tokens);
        CHECK(narrow.icon.empty());
        CHECK(narrow.action.empty());
        CHECK(narrow.text.width() <= 262.0f);
        CHECK(narrow.text.height() > metrics.measure(type_role::BODY, line.text).y);
        CHECK(narrow.text.centre().x == doctest::Approx(131.0f).epsilon(0.01));
        CHECK(narrow.text.centre().y == doctest::Approx(150.0f).epsilon(0.01));
        CHECK(measure(empty_state_props{}, metrics, tokens) == math::vec2(0.0f, 0.0f));
    }

    TEST_CASE("regression - phase4a panels-6 an empty state's line wraps in a narrow area, every word shown") {
        const fixed_text_metrics metrics;
        const token_set tokens = make_token_set(kit_test::builtin("Midnight"));
        // The Game view's hint (67 characters) in a 300 px panel: wider than the panel on one line.
        const std::string_view hint = "No camera shows the game: give an enabled entity a camera component";
        const f32 lineHeight = metrics.measure(type_role::BODY, std::string_view()).y;
        const math::vec2 natural = metrics.measure(type_role::BODY, hint);
        REQUIRE(natural.x > 300.0f);
        const math::vec2 wrapped = empty_state_text_size(hint, 300.0f, metrics);
        CHECK(wrapped.x <= 300.0f);
        const f32 lines = wrapped.y / lineHeight;
        CHECK(lines == doctest::Approx(std::ceil(natural.x / 300.0f)).epsilon(0.5));
        CHECK(lines >= 2.0f);
        // Wide enough, or no width to wrap at: one line at its natural size.
        CHECK(empty_state_text_size(hint, natural.x + 1.0f, metrics) == natural);
        CHECK(empty_state_text_size(hint, 0.0f, metrics) == natural);
        CHECK(empty_state_text_size({}, 300.0f, metrics) == metrics.measure(type_role::BODY, std::string_view()));

        // Drawn (with the bundled fonts, so its glyphs are drawn): the line whole in the record, its glyphs (muted)
        // inside the area on more than one line.
        kit_test::kit_test_frame frame;
        const std::array<std::filesystem::path, 1> folders = {editor_test::bundled_font_folder()};
        CONJURE_REQUIRE_OK(frame.kit().type().try_rebuild(kit_test::builtin("Midnight"), 1.0f, folders));
        const rect area = rect::at(math::vec2(20.0f, 20.0f), math::vec2(300.0f, 200.0f));
        const std::function<void()> body = [&] {
            (void) empty_state("hint", {.text = hint}, area);
        };
        frames(frame, body, 2);
        const ImGuiWindow *window = frame.frame(body);
        const record_item *item = frame.kit().record().find("hint");
        REQUIRE(item != nullptr);
        CHECK(frame.kit().record().text_of(*item) == hint);
        const f32 drawnLine = frame.kit().metrics().measure(type_role::BODY, std::string_view()).y;
        const empty_state_parts parts =
          arrange_empty_state({.text = hint}, area, frame.kit().metrics(), frame.kit().tokens());
        CHECK(parts.text.height() >= 2.0f * drawnLine);
        CHECK(parts.text.min.x >= area.min.x);
        CHECK(parts.text.max.x <= area.max.x);
        const theme_colour muted = frame.kit().tokens().colour(colour_token::MUTED);
        const rect drawn = kit_test::vertex_bounds(kit_test::window_draw_list(window), muted);
        REQUIRE_FALSE(drawn.empty());
        CHECK(drawn.min.x >= area.min.x);
        CHECK(drawn.max.x <= area.max.x);
        CHECK(drawn.height() > drawnLine);
    }

    /*=======================================================================*/
    // Tree view

    TEST_CASE("tree_view - draws only the rows it shows, 22 apart from its top, recorded as TREE_ROW items") {
        kit_test::kit_test_frame frame;
        tree_fixture tree;
        tree.count = 1000;
        const std::function<void()> body = [&] {
            tree.draw();
        };
        frames(frame, body, 2);
        // 600 px show 28 rows of 22 (the last cut).
        CHECK(tree.drawn == 28);
        const std::vector<record_item> rows = items_of(frame, widget_kind::TREE_ROW);
        REQUIRE(rows.size() == 28);
        CHECK(rows[0].bounds.min.y == 0.0f);
        CHECK(rows[0].bounds.height() == 22.0f);
        CHECK(rows[1].bounds.min.y == 22.0f);
        CHECK(rows[27].bounds.min.y == 594.0f);
        CHECK(frame.kit().record().key_of(rows[0]) == "row");
        CHECK(frame.kit().record().text_of(rows[0]) == "Cell");
        CHECK(frame.kit().record().text_of(rows[1]) == "Board");
        // The view itself is a CONTAINER keyed as the view, over the window's whole content.
        const record_item *view = frame.kit().record().find("tree");
        REQUIRE(view != nullptr);
        CHECK(view->kind == widget_kind::CONTAINER);
        CHECK(view->bounds == rect::at(math::vec2(0.0f, 0.0f), math::vec2(800.0f, 600.0f)));
        // The rows span the window's whole width, the scrollbar lying over them (3.16.12); the fill is 4 in from
        // each side.
        CHECK(rows[0].bounds.max.x == 800.0f);
        // No rows: nothing is drawn, and the view still opens.
        tree.count = 0;
        frames(frame, body, 2);
        CHECK(tree.drawn == 0);
        CHECK(items_of(frame, widget_kind::TREE_ROW).empty());
        CHECK(frame.kit().record().find("tree") != nullptr);
    }

    TEST_CASE("regression - phase3a a view's rows lie a row apart in a window with item spacing, its padding kept") {
        // open_view pushed the padding and then the spacing, and popped the last push after BeginChild: the spacing
        // went back to the parent's while the rows were submitted, and the padding of zero stayed pushed. In the
        // kit's test window (spacing 0) nothing showed; in the Widget gallery, a window with ImGui's item spacing,
        // every view's rows lay 4 px further apart than the clipper counts, and the last ones fell out of the view.
        kit_test::kit_test_frame frame;
        tree_fixture tree;
        tree.rows = mockup_rows();
        tree.props.size = math::vec2(262.0f, 22.0f * 9.0f);
        list_fixture log;
        log.props.look = list_look::LOG;
        log.props.size = math::vec2(0.0f, 19.0f * 3.0f);
        log.lines = {
            log_line{"12:02:41.118", "engine", "startup", core::log_level::INFO},
            log_line{"12:03:14.508", "audio", "clip not imported yet", core::log_level::WARN},
            log_line{"12:03:15.000", "editor", "persist failed", core::log_level::ERR},
        };
        table_fixture table;
        table.props.size = math::vec2(0.0f, 24.0f + 30.0f * 4.0f);
        ImVec2 spacingInside(-1.0f, -1.0f);
        ImVec2 paddingInside(-1.0f, -1.0f);
        ImVec2 spacingAfter(-1.0f, -1.0f);
        ImVec2 paddingAfter(-1.0f, -1.0f);
        const std::function<void()> body = [&] {
            // The stock style's spacing and padding, as a panel's window has them.
            ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(8.0f, 4.0f));
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(8.0f, 8.0f));
            {
                tree_view_props props = tree.props;
                props.rows = tree.rows.size();
                tree_view view("tree", props);
                while (view.step()) {
                    spacingInside = ImGui::GetStyle().ItemSpacing;
                    paddingInside = ImGui::GetStyle().WindowPadding;
                    for (usize index = view.first(); index < view.last(); ++index) {
                        view.row(index, tree.rows[index]);
                    }
                }
            }
            log.draw();
            table.draw();
            spacingAfter = ImGui::GetStyle().ItemSpacing;
            paddingAfter = ImGui::GetStyle().WindowPadding;
            ImGui::PopStyleVar(2);
        };
        frames(frame, body, 2);
        // Inside a view: no item spacing, and the window's padding as it was (a popup or tooltip a row opens takes it).
        CHECK(spacingInside.x == 0.0f);
        CHECK(spacingInside.y == 0.0f);
        CHECK(paddingInside.x == 8.0f);
        CHECK(paddingInside.y == 8.0f);
        // Every row a row apart, and all of them shown: the nine tree rows, the three lines, the four table rows.
        const auto apart = [&](widget_kind kind, f32 height, usize count) {
            CAPTURE(to_string(kind));
            const std::vector<record_item> rows = items_of(frame, kind);
            REQUIRE(rows.size() == count);
            for (usize index = 1; index < rows.size(); ++index) {
                CAPTURE(index);
                CHECK(rows[index].bounds.min.y - rows[index - 1].bounds.min.y == doctest::Approx(height));
                CHECK(rows[index].has(item_state_flags::VISIBLE));
            }
        };
        apart(widget_kind::TREE_ROW, 22.0f, 9);
        apart(widget_kind::LOG_ROW, 19.0f, 3);
        apart(widget_kind::TABLE_ROW, 30.0f, 4);
        CHECK(frame.kit().record().text_of(items_of(frame, widget_kind::LOG_ROW).back()).find("ERROR") !=
          std::string_view::npos);
        // What follows the views has the window's spacing and padding again: each view gives back what it pushed.
        CHECK(spacingAfter.x == 8.0f);
        CHECK(spacingAfter.y == 4.0f);
        CHECK(paddingAfter.x == 8.0f);
        CHECK(paddingAfter.y == 8.0f);
    }

    TEST_CASE("tree_view - cost does not grow with the rows outside the view: 10k, 100k and 1M rows draw the same") {
        // 3.16.10: the hierarchy's tree under 0.15 ms at any entity count. The view submits, records and paints the
        // rows the window shows (and the keyboard's row), so a frame's work is the same at every count, at the top
        // and at the bottom of the rows alike. Each count is drawn in a context of its own, from the same start.
        struct sample {
            usize drawn = 0;
            usize recorded = 0;
            usize vertices = 0;
        };
        std::vector<sample> tops = {};
        std::vector<sample> bottoms = {};
        for (const usize count : {static_cast<usize>(10000), static_cast<usize>(100000), static_cast<usize>(1000000)}) {
            CAPTURE(count);
            kit_test::kit_test_frame frame;
            enable_keyboard();
            tree_fixture tree;
            tree.count = count;
            const std::function<void()> body = [&] {
                tree.draw();
            };
            const auto measure_frame = [&]() {
                frames(frame, body);
                sample taken = {};
                taken.drawn = tree.drawn;
                taken.recorded = frame.kit().record().items().size();
                taken.vertices = static_cast<usize>(view_window(frame, "tree")->DrawList->VtxBuffer.Size);
                return taken;
            };
            frames(frame, body, 3);
            tops.push_back(measure_frame());
            // The last row, through the keyboard's End: the row is revealed and drawn without walking the others.
            click(frame, math::vec2(100.0f, 11.0f), body);
            frames(frame, body, 2);
            press(frame, ImGuiKey_End, body);
            frame.set_mouse(math::vec2(900.0f, 700.0f), false);
            frames(frame, body, 3);
            CHECK(tree.cursor == count - 1);
            bottoms.push_back(measure_frame());
        }
        for (usize index = 1; index < tops.size(); ++index) {
            CAPTURE(index);
            CHECK(tops[index].drawn == tops[0].drawn);
            CHECK(tops[index].recorded == tops[0].recorded);
            CHECK(tops[index].vertices == tops[0].vertices);
            CHECK(bottoms[index].drawn == bottoms[0].drawn);
            CHECK(bottoms[index].recorded == bottoms[0].recorded);
            CHECK(bottoms[index].vertices == bottoms[0].vertices);
        }
        // The rows 600 px show, and at the bottom the empty area below the last row.
        CHECK(tops[0].drawn == 28);
        CHECK(bottoms[0].drawn <= 29);
    }

    TEST_CASE("tree_view - a selected row is accentSoft from x 4 with everything on it in accentText") {
        kit_test::kit_test_frame frame;
        load_fonts(frame);
        tree_fixture tree;
        tree.rows = mockup_rows();
        tree.props.size = math::vec2(262.0f, 300.0f);
        const std::function<void()> body = [&] {
            tree.draw();
        };
        frames(frame, body, 2);
        const record_item *selected = item_with(frame, widget_kind::TREE_ROW, "Cell (19)");
        REQUIRE(selected != nullptr);
        CHECK(selected->fill == colour_token::ACCENT_SOFT);
        CHECK(selected->text == colour_token::ACCENT_TEXT);
        CHECK(frame.kit().record().text_of(*selected) == "Cell (19) 2 pinned");
        const ImDrawList &list = *view_window(frame, "tree")->DrawList;
        const std::optional<rect> fill = bounds_in(list, colour_of(frame, colour_token::ACCENT_SOFT), selected->bounds);
        REQUIRE(fill.has_value());
        const rect expected{math::vec2(4.0f, selected->bounds.min.y), math::vec2(258.0f, selected->bounds.max.y)};
        CHECK(kit_test::near(*fill, expected));
        // Inside the selected row only its fill and accentText are drawn (the badge, the dot and the prefab icon's own
        // accent take it), never the persist, play or accent colours they have on other rows.
        const rect inside = selected->bounds;
        CHECK(vertices_in(list, colour_of(frame, colour_token::ACCENT_TEXT), inside) > 0);
        CHECK(vertices_in(list, colour_of(frame, colour_token::PERSIST), inside) == 0);
        CHECK(vertices_in(list, colour_of(frame, colour_token::PLAY), inside) == 0);
        CHECK(vertices_in(list, colour_of(frame, colour_token::ACCENT), inside) == 0);

        // Other rows: clear at rest, the root in HEADING strong, a dimmed row dimmed, the badge persist, the dot play.
        const record_item *root = item_with(frame, widget_kind::TREE_ROW, "grid_sweeper");
        REQUIRE(root != nullptr);
        CHECK(root->fill == colour_token::CLEAR);
        CHECK(root->role == type_role::HEADING);
        CHECK(root->text == colour_token::STRONG);
        const record_item *dimmed = item_with(frame, widget_kind::TREE_ROW, "Disabled");
        REQUIRE(dimmed != nullptr);
        CHECK(dimmed->text == colour_token::DIMMED_TEXT);
        const record_item *camera = item_with(frame, widget_kind::TREE_ROW, "Camera");
        REQUIRE(camera != nullptr);
        CHECK(frame.kit().record().text_of(*camera) == "Camera entity");
        CHECK(vertices_in(list, colour_of(frame, colour_token::PERSIST), camera->bounds) > 0);
        const record_item *state = item_with(frame, widget_kind::TREE_ROW, "GameState");
        REQUIRE(state != nullptr);
        CHECK(vertices_in(list, colour_of(frame, colour_token::PLAY), state->bounds) > 0);
        const record_item *board = item_with(frame, widget_kind::TREE_ROW, "Board");
        REQUIRE(board != nullptr);
        CHECK(frame.kit().record().text_of(*board) == "Board 64");
    }

    TEST_CASE("tree_view - a pinned row draws its pin in the persist colour and its dot in the play colour") {
        // editor UX round 2, item 15: the Hierarchy in play shows a pin and a dot, no pin text; with markers a row that
        // shows neither keeps their columns empty, and the hint shows over them.
        kit_test::kit_test_frame frame;
        load_fonts(frame);
        tree_fixture tree;
        tree.rows.push_back({.name = "Pinned", .icon = "entity.prefab", .count = "3", .changed = true,
          .pinned = true, .markers = true});
        tree.rows.push_back({.name = "Plain", .icon = "entity.prefab", .hint = "Not pinned", .markers = true});
        tree.rows.push_back({.name = "Camera", .icon = "entity.camera", .pinned = true});
        tree.props.size = math::vec2(262.0f, 300.0f);
        const std::function<void()> body = [&] {
            tree.draw();
        };
        frames(frame, body, 2);
        const ImDrawList &list = *view_window(frame, "tree")->DrawList;
        const theme_colour persist = colour_of(frame, colour_token::PERSIST);
        const theme_colour play = colour_of(frame, colour_token::PLAY);
        const auto parts_of = [&](std::string_view name, usize index) {
            const record_item *item = item_with(frame, widget_kind::TREE_ROW, name);
            REQUIRE(item != nullptr);
            CHECK(frame.kit().record().text_of(*item) == (index == 0 ? "Pinned 3" : name));
            return std::pair{*item, arrange_tree_row(tree.rows[index], item->bounds, frame.kit().metrics(),
              frame.kit().tokens())};
        };
        // The pinned and changed row: the pin in its column in persist, the dot in its column in play.
        const auto [pinnedItem, pinned] = parts_of("Pinned", 0);
        const std::optional<rect> pin = bounds_in(list, persist, pinnedItem.bounds);
        REQUIRE(pin.has_value());
        CHECK(pin->min.x >= pinned.pin.min.x - 1.0f);
        CHECK(pin->max.x <= pinned.pin.max.x + 1.0f);
        const std::optional<rect> dot = bounds_in(list, play, pinnedItem.bounds);
        REQUIRE(dot.has_value());
        CHECK(dot->min.x >= pinned.dot.min.x - 1.0f);
        CHECK(dot->max.x <= pinned.dot.max.x + 1.0f);
        CHECK(pin->max.x < dot->min.x);
        // A row with markers and nothing to show: neither colour, the columns kept.
        const auto [plainItem, plainParts] = parts_of("Plain", 1);
        CHECK_FALSE(bounds_in(list, persist, plainItem.bounds).has_value());
        CHECK_FALSE(bounds_in(list, play, plainItem.bounds).has_value());
        CHECK(plainParts.pin.min.x == pinned.pin.min.x);
        CHECK(plainParts.dot.min.x == pinned.dot.min.x);
        // Without markers, a pinned row's pin sits in the same column, in persist, left of its kept (undrawn) dot.
        const auto [cameraItem, camera] = parts_of("Camera", 2);
        const std::optional<rect> cameraPin = bounds_in(list, persist, cameraItem.bounds);
        REQUIRE(cameraPin.has_value());
        CHECK(cameraPin->max.x <= camera.pin.max.x + 1.0f);
        CHECK(camera.pin.max.x == pinned.pin.max.x);
        CHECK_FALSE(bounds_in(list, play, cameraItem.bounds).has_value());

        // The hint shows over the reserved (empty) pin column of a row with markers.
        frame.set_mouse(plainParts.pin.centre(), false);
        frames(frame, body, 40);
        CHECK(item_with(frame, widget_kind::LABEL, "Not pinned") != nullptr);
    }

    TEST_CASE("tree_view - hovered and held rows take the ghost steps, a selected row the selected steps (S1)") {
        kit_test::kit_test_frame frame;
        tree_fixture tree;
        tree.rows = mockup_rows();
        tree.props.size = math::vec2(262.0f, 300.0f);
        const std::function<void()> body = [&] {
            tree.draw();
        };
        frames(frame, body, 2);
        const math::vec2 camera = centre_of(frame, widget_kind::TREE_ROW, "Camera");
        const math::vec2 selected = centre_of(frame, widget_kind::TREE_ROW, "Cell (19)");
        const math::vec2 dimmed = centre_of(frame, widget_kind::TREE_ROW, "Disabled");

        frame.set_mouse(camera, false);
        frames(frame, body, 2);
        CHECK(item_with(frame, widget_kind::TREE_ROW, "Camera")->fill == colour_token::GHOST_HOVERED);
        frame.set_mouse(camera, true);
        frames(frame, body);
        CHECK(item_with(frame, widget_kind::TREE_ROW, "Camera")->fill == colour_token::GHOST_HELD);
        frame.set_mouse(camera, false);
        frames(frame, body);
        wait(frame, body);

        frame.set_mouse(selected, false);
        frames(frame, body, 2);
        CHECK(item_with(frame, widget_kind::TREE_ROW, "Cell (19)")->fill == colour_token::SELECTED_HOVERED);
        frame.set_mouse(selected, true);
        frames(frame, body);
        CHECK(item_with(frame, widget_kind::TREE_ROW, "Cell (19)")->fill == colour_token::SELECTED_HELD);
        CHECK(item_with(frame, widget_kind::TREE_ROW, "Cell (19)")->text == colour_token::ACCENT_TEXT);
        frame.set_mouse(selected, false);
        frames(frame, body);
        wait(frame, body);

        // A dimmed name is DIMMED_TEXT at rest and muted on the hovered fill, which the dimmed ink does not read on.
        frame.set_mouse(dimmed, false);
        frames(frame, body, 2);
        CHECK(item_with(frame, widget_kind::TREE_ROW, "Disabled")->text == colour_token::MUTED);
    }

    TEST_CASE("tree_view - a click selects, with multiSelect Ctrl toggles, Shift asks for a range and both add one") {
        kit_test::kit_test_frame frame;
        tree_fixture tree;
        tree.rows = mockup_rows();
        const std::function<void()> body = [&] {
            tree.draw();
        };
        frames(frame, body, 2);
        const math::vec2 camera = centre_of(frame, widget_kind::TREE_ROW, "Camera");
        const math::vec2 board = centre_of(frame, widget_kind::TREE_ROW, "Board");

        // Single selection: every click replaces.
        click_with(frame, camera, ImGuiMod_Ctrl, body);
        wait(frame, body);
        REQUIRE(tree.log.selects.size() == 1);
        CHECK(tree.log.selects[0] == tree_select{1, select_mode::REPLACE});
        CHECK(tree.cursor == 1);
        tree.log.clear();

        tree.props.multiSelect = true;
        click(frame, camera, body);
        wait(frame, body);
        click_with(frame, board, ImGuiMod_Ctrl, body);
        wait(frame, body);
        click_with(frame, board, ImGuiMod_Shift, body);
        wait(frame, body);
        click_with(frame, camera, ImGuiMod_Ctrl | ImGuiMod_Shift, body);
        wait(frame, body);
        REQUIRE(tree.log.selects.size() == 4);
        CHECK(tree.log.selects[0] == tree_select{1, select_mode::REPLACE});
        CHECK(tree.log.selects[1] == tree_select{3, select_mode::TOGGLE});
        CHECK(tree.log.selects[2] == tree_select{3, select_mode::RANGE});
        CHECK(tree.log.selects[3] == tree_select{1, select_mode::RANGE_ADD});
        CHECK(tree.log.toggles.empty());
        CHECK(tree.log.activates.empty());
    }

    TEST_CASE("tree_view - the open arrow and Ctrl Enter open a source separately from selection and folding") {
        kit_test::kit_test_frame frame;
        enable_keyboard();
        tree_fixture tree;
        tree.rows = mockup_rows();
        tree.rows[3].openHint = "Open Prefab";
        const std::function<void()> body = [&] { tree.draw(); };
        frames(frame, body, 2);
        const auto *board = item_with(frame, widget_kind::TREE_ROW, "Board");
        REQUIRE(board != nullptr);
        const auto bounds = board->bounds;
        const auto parts = arrange_tree_row(tree.rows[3], bounds, frame.kit().metrics(), frame.kit().tokens());
        click(frame, parts.open.centre(), body);
        wait(frame, body);
        CHECK(tree.log.opens == std::vector<usize>{3});
        CHECK(tree.log.selects.empty());
        CHECK(tree.log.toggles.empty());
        CHECK(tree.log.activates.empty());

        click(frame, bounds.centre(), body);
        wait(frame, body);
        REQUIRE(tree.cursor == 3);
        tree.log.clear();
        kit_test::key(ImGuiMod_Ctrl, true);
        frames(frame, body);
        press(frame, ImGuiKey_Enter, body);
        kit_test::key(ImGuiMod_Ctrl, false);
        frames(frame, body);
        CHECK(tree.log.opens == std::vector<usize>{3});
        CHECK(tree.log.selects.empty());
        CHECK(tree.log.toggles.empty());
        CHECK(tree.log.activates.empty());
    }

    TEST_CASE("tree_view - a click on the chevron toggles the row and selects nothing, a double click activates") {
        kit_test::kit_test_frame frame;
        tree_fixture tree;
        tree.rows = mockup_rows();
        const std::function<void()> body = [&] {
            tree.draw();
        };
        frames(frame, body, 2);
        const record_item *board = item_with(frame, widget_kind::TREE_ROW, "Board");
        REQUIRE(board != nullptr);
        // Board is at depth 1: its chevron at 4 + 6 + 16 = 26 to 36.
        const math::vec2 chevron(31.0f, board->bounds.centre().y);
        click(frame, chevron, body);
        wait(frame, body);
        REQUIRE(tree.log.toggles.size() == 1);
        CHECK(tree.log.toggles[0] == tree_toggle{3, false});
        CHECK(tree.log.selects.empty());
        // A collapsed row asks to expand.
        tree.rows[3].expanded = false;
        click(frame, chevron, body);
        wait(frame, body);
        REQUIRE(tree.log.toggles.size() == 2);
        CHECK(tree.log.toggles[1] == tree_toggle{3, true});
        // The chevron's space of a row without children is the row's: it selects.
        const record_item *camera = item_with(frame, widget_kind::TREE_ROW, "Camera");
        REQUIRE(camera != nullptr);
        click(frame, math::vec2(31.0f, camera->bounds.centre().y), body);
        wait(frame, body);
        CHECK(tree.log.toggles.size() == 2);
        REQUIRE(tree.log.selects.size() == 1);
        CHECK(tree.log.selects[0].row == 1);

        // A double click on the name activates the row (and selects it).
        tree.log.clear();
        const math::vec2 name = board->bounds.centre();
        click(frame, name, body);
        click(frame, name, body);
        wait(frame, body);
        REQUIRE(tree.log.activates.size() == 1);
        CHECK(tree.log.activates[0] == 3);
        CHECK(tree.log.toggles.empty());
    }

    TEST_CASE("tree_view - a click below the rows clears, the right button asks for its row's menu or the view's") {
        kit_test::kit_test_frame frame;
        tree_fixture tree;
        tree.rows = mockup_rows();
        const std::function<void()> body = [&] {
            tree.draw();
        };
        frames(frame, body, 2);
        click(frame, math::vec2(300.0f, 500.0f), body);
        wait(frame, body);
        REQUIRE(tree.log.selects.size() == 1);
        CHECK(tree.log.selects[0].mode == select_mode::CLEAR);
        CHECK(tree.log.selects[0].row == NO_VIEW_ROW);

        right_click(frame, centre_of(frame, widget_kind::TREE_ROW, "GameState"), body);
        right_click(frame, math::vec2(300.0f, 500.0f), body);
        REQUIRE(tree.log.contexts.size() == 2);
        CHECK(tree.log.contexts[0] == 2);
        CHECK(tree.log.contexts[1] == NO_VIEW_ROW);
        // A right button that went down elsewhere asks for nothing.
        frame.set_mouse(math::vec2(300.0f, 500.0f), false);
        frames(frame, body);
        ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Right, true);
        frames(frame, body);
        frame.set_mouse(centre_of(frame, widget_kind::TREE_ROW, "Camera"), false);
        frames(frame, body);
        ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Right, false);
        frames(frame, body);
        CHECK(tree.log.contexts.size() == 2);
    }

    TEST_CASE("tree_view - keyboard: Up and Down select the next row, Home and End jump, Shift extends, a page") {
        kit_test::kit_test_frame frame;
        enable_keyboard();
        tree_fixture tree;
        tree.count = 500;
        tree.props.multiSelect = true;
        bool elsewhere = true;
        const std::function<void()> body = [&] {
            if (elsewhere) {
                // The keyboard is another window's (none here): the view takes no key.
                ImGui::SetWindowFocus(nullptr);
            }
            tree.draw();
        };
        frames(frame, body, 2);
        press(frame, ImGuiKey_DownArrow, body);
        press(frame, ImGuiKey_End, body);
        CHECK(tree.log.selects.empty());
        CHECK_FALSE(tree.keyboard);

        elsewhere = false;
        click(frame, math::vec2(100.0f, 2.0f * 22.0f + 11.0f), body);
        frames(frame, body, 2);
        CHECK(tree.keyboard);
        CHECK(tree.cursor == 2);
        tree.log.clear();
        press(frame, ImGuiKey_DownArrow, body);
        press(frame, ImGuiKey_DownArrow, body);
        press(frame, ImGuiKey_UpArrow, body);
        REQUIRE(tree.log.selects.size() == 3);
        CHECK(tree.log.selects[0] == tree_select{3, select_mode::REPLACE});
        CHECK(tree.log.selects[1] == tree_select{4, select_mode::REPLACE});
        CHECK(tree.log.selects[2] == tree_select{3, select_mode::REPLACE});
        CHECK(tree.cursor == 3);
        // The keyboard's row has ImGui's focus and shows the focus ring.
        frames(frame, body, 2);
        const std::vector<record_item> rows = items_of(frame, widget_kind::TREE_ROW);
        REQUIRE(rows.size() > 3);
        CHECK(rows[3].has(item_state_flags::FOCUSED));
        CHECK_FALSE(rows[2].has(item_state_flags::FOCUSED));

        tree.log.clear();
        press(frame, ImGuiKey_DownArrow, body, ImGuiMod_Shift);
        press(frame, ImGuiKey_End, body);
        press(frame, ImGuiKey_Home, body, ImGuiMod_Shift);
        press(frame, ImGuiKey_PageDown, body);
        REQUIRE(tree.log.selects.size() == 4);
        CHECK(tree.log.selects[0] == tree_select{4, select_mode::RANGE});
        CHECK(tree.log.selects[1] == tree_select{499, select_mode::REPLACE});
        CHECK(tree.log.selects[2] == tree_select{0, select_mode::RANGE});
        // A page is the rows the window shows less one: 600 / 22 = 27, so 26.
        CHECK(tree.log.selects[3] == tree_select{26, select_mode::REPLACE});
        // The row the keyboard went to is scrolled into view.
        frames(frame, body, 2);
        CHECK(item_with(frame, widget_kind::TREE_ROW, NAMES[26 % NAMES.size()]) != nullptr);
        tree.log.clear();
        press(frame, ImGuiKey_End, body);
        frames(frame, body, 2);
        const ImGuiWindow *window = view_window(frame, "tree");
        CHECK(window->Scroll.y > 0.0f);
        CHECK(window->Scroll.y == doctest::Approx(window->ScrollMax.y));
        // Up from the first row stays on it; Down from the last stays on it.
        press(frame, ImGuiKey_DownArrow, body);
        CHECK(tree.cursor == 499);
        press(frame, ImGuiKey_Home, body);
        press(frame, ImGuiKey_UpArrow, body);
        CHECK(tree.cursor == 0);
    }

    TEST_CASE("tree_view - keyboard: Left collapses then goes to the parent, Right expands then to the first child") {
        kit_test::kit_test_frame frame;
        enable_keyboard();
        tree_fixture tree;
        tree.rows = mockup_rows();
        const std::function<void()> body = [&] {
            tree.draw();
        };
        frames(frame, body, 2);
        // On Cell (row 4, parent Board at 3): Left goes to the parent, which is expanded.
        click(frame, centre_of(frame, widget_kind::TREE_ROW, "Cell"), body);
        wait(frame, body);
        tree.log.clear();
        press(frame, ImGuiKey_LeftArrow, body);
        REQUIRE(tree.log.selects.size() == 1);
        CHECK(tree.log.selects[0] == tree_select{3, select_mode::REPLACE});
        CHECK(tree.log.toggles.empty());
        CHECK(tree.cursor == 3);
        // On Board, expanded: Left collapses it.
        press(frame, ImGuiKey_LeftArrow, body);
        REQUIRE(tree.log.toggles.size() == 1);
        CHECK(tree.log.toggles[0] == tree_toggle{3, false});
        // Right on an expanded row goes to its first child; on a collapsed one it expands.
        press(frame, ImGuiKey_RightArrow, body);
        CHECK(tree.log.selects.back() == tree_select{4, select_mode::REPLACE});
        tree.rows[3].expanded = false;
        press(frame, ImGuiKey_UpArrow, body);
        CHECK(tree.cursor == 3);
        tree.log.clear();
        press(frame, ImGuiKey_RightArrow, body);
        REQUIRE(tree.log.toggles.size() == 1);
        CHECK(tree.log.toggles[0] == tree_toggle{3, true});
        CHECK(tree.log.selects.empty());
        // Right on a row without children, Left on a top row without parent: nothing.
        press(frame, ImGuiKey_Home, body);
        tree.log.clear();
        tree.rows[0].expanded = false;
        tree.rows[0].hasChildren = false;
        press(frame, ImGuiKey_RightArrow, body);
        press(frame, ImGuiKey_LeftArrow, body);
        CHECK(tree.log.toggles.empty());
        CHECK(tree.log.selects.empty());
        // Enter activates the keyboard's row.
        press(frame, ImGuiKey_Enter, body);
        REQUIRE(tree.log.activates.size() == 1);
        CHECK(tree.log.activates[0] == 0);
    }

    TEST_CASE("tree_view - keyboard: no key moves above firstKeyRow, so a heading row takes the pointer alone") {
        kit_test::kit_test_frame frame;
        enable_keyboard();
        tree_fixture tree;
        tree.rows = mockup_rows();
        tree.props.multiSelect = true;
        tree.props.firstKeyRow = 1;
        const std::function<void()> body = [&] {
            tree.draw();
        };
        frames(frame, body, 2);
        // From Camera, the first row under the heading: Up stays, Page Up stays, Home stays.
        click(frame, centre_of(frame, widget_kind::TREE_ROW, "Camera"), body);
        wait(frame, body);
        tree.log.clear();
        press(frame, ImGuiKey_UpArrow, body);
        press(frame, ImGuiKey_PageUp, body);
        press(frame, ImGuiKey_Home, body);
        REQUIRE(tree.log.selects.size() == 3);
        for (const tree_select &select : tree.log.selects) {
            CHECK(select == tree_select{1, select_mode::REPLACE});
        }
        CHECK(tree.cursor == 1);
        // From Cell (row 4): Home goes to Camera, Shift+Home asks for the range to it, Page Up stops at it.
        click(frame, centre_of(frame, widget_kind::TREE_ROW, "Cell"), body);
        wait(frame, body);
        tree.log.clear();
        press(frame, ImGuiKey_Home, body, ImGuiMod_Shift);
        CHECK(tree.log.selects.back() == tree_select{1, select_mode::RANGE});
        click(frame, centre_of(frame, widget_kind::TREE_ROW, "Cell"), body);
        wait(frame, body);
        press(frame, ImGuiKey_PageUp, body, ImGuiMod_Shift);
        CHECK(tree.log.selects.back() == tree_select{1, select_mode::RANGE});
        click(frame, centre_of(frame, widget_kind::TREE_ROW, "Cell"), body);
        wait(frame, body);
        press(frame, ImGuiKey_Home, body);
        CHECK(tree.log.selects.back() == tree_select{1, select_mode::REPLACE});
        // Left on Camera, whose parent is the heading: it stays, asking for nothing.
        tree.log.clear();
        press(frame, ImGuiKey_LeftArrow, body);
        CHECK(tree.log.selects.empty());
        CHECK(tree.log.toggles.empty());
        CHECK(tree.cursor == 1);
        // Left on Cell still goes to its parent Board, below firstKeyRow.
        click(frame, centre_of(frame, widget_kind::TREE_ROW, "Cell"), body);
        wait(frame, body);
        tree.log.clear();
        press(frame, ImGuiKey_LeftArrow, body);
        REQUIRE(tree.log.selects.size() == 1);
        CHECK(tree.log.selects[0] == tree_select{3, select_mode::REPLACE});
        // The heading clicked: Down goes under it, Up stays on it; its chevron's keys still work.
        click(frame, centre_of(frame, widget_kind::TREE_ROW, "grid_sweeper"), body);
        wait(frame, body);
        tree.log.clear();
        press(frame, ImGuiKey_UpArrow, body);
        CHECK(tree.cursor == 0);
        press(frame, ImGuiKey_LeftArrow, body);
        REQUIRE(tree.log.toggles.size() == 1);
        CHECK(tree.log.toggles[0] == tree_toggle{0, false});
        press(frame, ImGuiKey_DownArrow, body);
        CHECK(tree.log.selects.back() == tree_select{1, select_mode::REPLACE});
        // With no row at or below firstKeyRow (the heading collapsed), no key moves.
        tree.rows.resize(1);
        tree.rows[0].expanded = false;
        click(frame, centre_of(frame, widget_kind::TREE_ROW, "grid_sweeper"), body);
        wait(frame, body);
        tree.log.clear();
        for (const ImGuiKey key : {ImGuiKey_UpArrow, ImGuiKey_DownArrow, ImGuiKey_Home, ImGuiKey_End}) {
            press(frame, key, body);
        }
        CHECK(tree.log.selects.empty());
        press(frame, ImGuiKey_RightArrow, body);
        REQUIRE(tree.log.toggles.size() == 1);
        CHECK(tree.log.toggles[0] == tree_toggle{0, true});
    }

    TEST_CASE("tree_view - the keys it claims are its own: Enter activates the keyboard's row and never presses it") {
        kit_test::kit_test_frame frame;
        enable_keyboard();
        tree_fixture tree;
        tree.count = 40;
        const std::function<void()> body = [&] {
            tree.draw();
        };
        frames(frame, body, 2);
        click(frame, math::vec2(100.0f, 11.0f), body);
        frames(frame, body, 2);
        press(frame, ImGuiKey_DownArrow, body);
        frames(frame, body);
        CHECK(tree.cursor == 1);
        // ImGui's focus follows the keyboard's row, with its cursor showing.
        const std::vector<record_item> rows = items_of(frame, widget_kind::TREE_ROW);
        REQUIRE(rows.size() > 2);
        CHECK(ImGui::GetCurrentContext()->NavId == rows[1].id);
        CHECK(ImGui::GetCurrentContext()->NavCursorVisible);
        // Enter is the view's: it activates the row, and ImGui's navigation does not also press it (a selection).
        tree.log.clear();
        press(frame, ImGuiKey_Enter, body);
        REQUIRE(tree.log.activates.size() == 1);
        CHECK(tree.log.activates[0] == 1);
        CHECK(tree.log.selects.empty());
        // Space stays ImGui's activation, which presses the focused row: it selects it.
        press(frame, ImGuiKey_Space, body);
        REQUIRE(tree.log.selects.size() == 1);
        CHECK(tree.log.selects[0] == tree_select{1, select_mode::REPLACE});
        CHECK(tree.log.toggles.empty());
    }

    TEST_CASE("tree_view - drag and drop: before, after, inside, before an expanded row's first child, at the end") {
        kit_test::kit_test_frame frame;
        tree_fixture tree;
        tree.rows = mockup_rows();
        tree.props.dragDrop = true;
        tree.props.size = math::vec2(262.0f, 400.0f);
        const std::function<void()> body = [&] {
            tree.draw();
        };
        frames(frame, body, 2);
        const auto row_of = [&](std::string_view name) {
            const record_item *item = item_with(frame, widget_kind::TREE_ROW, name);
            REQUIRE(item != nullptr);
            return item->bounds;
        };
        // Drags 'source' to 'at' and lets go there; returns the bounds of the accent drawn in 'band' (the marker; the
        // prefab and script icons carry accent too, away from the rows' edges) just before the release.
        const auto drag = [&](std::string_view source, const math::vec2 &at, const rect &band) {
            const math::vec2 from = row_of(source).centre();
            frame.set_mouse(from, false);
            frames(frame, body);
            frame.set_mouse(from, true);
            frames(frame, body);
            frame.set_mouse(from + math::vec2(0.0f, 12.0f), true);
            frames(frame, body);
            CHECK(tree.dragSource.has_value() == tree.props.dragDrop);
            frame.set_mouse(at, true);
            frames(frame, body, 2);
            const ImDrawList &list = *view_window(frame, "tree")->DrawList;
            const std::optional<rect> marker = bounds_in(list, colour_of(frame, colour_token::ACCENT), band);
            frame.set_mouse(at, false);
            frames(frame, body);
            wait(frame, body);
            return marker;
        };

        const auto band_at = [](f32 y) {
            return rect{math::vec2(0.0f, y - 1.5f), math::vec2(262.0f, y + 1.5f)};
        };
        const rect anywhere = rect::at(math::vec2(0.0f, 0.0f), math::vec2(262.0f, 400.0f));

        // Onto the top quarter of GameState: before it, a 2 px line at its top from its indent.
        const rect state = row_of("GameState");
        std::optional<rect> marker = drag("Camera", math::vec2(150.0f, state.min.y + 2.0f), band_at(state.min.y));
        REQUIRE(tree.log.drops.size() == 1);
        CHECK(tree.log.drops[0] == tree_drop{1, 2, drop_place::BEFORE});
        REQUIRE(marker.has_value());
        CHECK(marker->min.x == doctest::Approx(4.0f + 6.0f + 16.0f).epsilon(0.05));
        CHECK(marker->height() == doctest::Approx(2.0f).epsilon(0.5));
        CHECK(std::abs(marker->centre().y - state.min.y) <= 1.0f);
        // Its bottom quarter: after it.
        tree.log.clear();
        marker = drag("Camera", math::vec2(150.0f, state.max.y - 2.0f), band_at(state.max.y));
        REQUIRE(tree.log.drops.size() == 1);
        CHECK(tree.log.drops[0] == tree_drop{1, 2, drop_place::AFTER});
        REQUIRE(marker.has_value());
        CHECK(std::abs(marker->centre().y - state.max.y) <= 1.0f);
        // Its middle: inside it, an accent outline around its fill.
        tree.log.clear();
        marker = drag("Camera", state.centre(), state);
        REQUIRE(tree.log.drops.size() == 1);
        CHECK(tree.log.drops[0] == tree_drop{1, 2, drop_place::INSIDE});
        REQUIRE(marker.has_value());
        CHECK(marker->height() >= state.height() - 1.0f);
        // The bottom of the expanded Board: before its first child, a line at the child's depth.
        tree.log.clear();
        const rect board = row_of("Board");
        marker = drag("Camera", math::vec2(150.0f, board.max.y - 2.0f), band_at(board.max.y));
        REQUIRE(tree.log.drops.size() == 1);
        CHECK(tree.log.drops[0] == tree_drop{1, 4, drop_place::BEFORE});
        REQUIRE(marker.has_value());
        CHECK(marker->min.x == doctest::Approx(4.0f + 6.0f + 32.0f).epsilon(0.05));
        // Below the rows: the end.
        tree.log.clear();
        const f32 bottom = row_of("Disabled").max.y;
        marker = drag("Camera", math::vec2(150.0f, 380.0f), band_at(bottom));
        REQUIRE(tree.log.drops.size() == 1);
        CHECK(tree.log.drops[0] == tree_drop{1, NO_VIEW_ROW, drop_place::END});
        REQUIRE(marker.has_value());
        CHECK(marker->min.x == doctest::Approx(4.0f + 6.0f).epsilon(0.1));
        // Onto itself, or onto a row that refuses drops: nothing.
        tree.log.clear();
        const rect camera = row_of("Camera");
        CHECK_FALSE(drag("Camera", math::vec2(150.0f, camera.min.y + 3.0f), band_at(camera.min.y)).has_value());
        tree.rows[2].drops = tree_drop_flags::NONE;
        (void) drag("Camera", state.centre(), anywhere);
        CHECK(tree.log.drops.empty());
        // A row that takes no children splits at its middle: before or after it.
        tree.rows[2].drops = tree_drop_flags::BEFORE | tree_drop_flags::AFTER;
        (void) drag("Camera", math::vec2(150.0f, state.centre().y + 2.0f), anywhere);
        REQUIRE(tree.log.drops.size() == 1);
        CHECK(tree.log.drops[0] == tree_drop{1, 2, drop_place::AFTER});
        // Without dragDrop rows are never dragged.
        tree.log.clear();
        tree.props.dragDrop = false;
        (void) drag("Camera", state.centre(), anywhere);
        CHECK(tree.log.drops.empty());
    }

    TEST_CASE("tree_view - preview_drop shows a drop's marker without a drag, a drag shows its own instead") {
        // The Widget gallery's drop line (3.16.11): the marker a drag would show, with nothing dragged or reported.
        kit_test::kit_test_frame frame;
        tree_fixture tree;
        tree.rows = mockup_rows();
        tree.props.dragDrop = true;
        tree.props.size = math::vec2(262.0f, 400.0f);
        usize previewRow = NO_VIEW_ROW;
        drop_place previewPlace = drop_place::BEFORE;
        const std::function<void()> body = [&] {
            tree_view_props shown = tree.props;
            shown.rows = tree.rows.size();
            tree_view view("tree", shown);
            view.preview_drop(previewRow, previewPlace);
            while (view.step()) {
                for (usize index = view.first(); index < view.last(); ++index) {
                    view.row(index, tree.rows[index]);
                }
            }
            tree.log.take(view.events());
            tree.dragSource = view.drag_source();
        };
        const auto row_of = [&](std::string_view name) {
            const record_item *item = item_with(frame, widget_kind::TREE_ROW, name);
            REQUIRE(item != nullptr);
            return item->bounds;
        };
        const auto band_at = [](f32 y) {
            return rect{math::vec2(0.0f, y - 1.5f), math::vec2(262.0f, y + 1.5f)};
        };
        const auto marker_in = [&](const rect &band) {
            const ImDrawList &list = *view_window(frame, "tree")->DrawList;
            return bounds_in(list, colour_of(frame, colour_token::ACCENT), band);
        };
        // A preview asked for no row shows nothing.
        frames(frame, body, 2);
        const rect state = row_of("GameState");
        const rect board = row_of("Board");
        const rect last = row_of("Disabled");
        CHECK_FALSE(marker_in(band_at(state.min.y)).has_value());

        // Before GameState: the 2 px line at its top from its indent, as the drag test's.
        previewRow = 2;
        previewPlace = drop_place::BEFORE;
        frames(frame, body);
        std::optional<rect> marker = marker_in(band_at(state.min.y));
        REQUIRE(marker.has_value());
        CHECK(marker->min.x == doctest::Approx(4.0f + 6.0f + 16.0f).epsilon(0.05));
        CHECK(marker->height() == doctest::Approx(2.0f).epsilon(0.5));
        // After it: at its bottom.
        previewPlace = drop_place::AFTER;
        frames(frame, body);
        marker = marker_in(band_at(state.max.y));
        REQUIRE(marker.has_value());
        CHECK(std::abs(marker->centre().y - state.max.y) <= 1.0f);
        // Inside it: the outline around its fill.
        previewPlace = drop_place::INSIDE;
        frames(frame, body);
        marker = marker_in(state);
        REQUIRE(marker.has_value());
        CHECK(marker->height() >= state.height() - 1.0f);
        // After the expanded Board: before its first child, one depth further in.
        previewRow = 3;
        previewPlace = drop_place::AFTER;
        frames(frame, body);
        marker = marker_in(band_at(board.max.y));
        REQUIRE(marker.has_value());
        CHECK(marker->min.x == doctest::Approx(4.0f + 6.0f + 32.0f).epsilon(0.05));
        // At the end: below the rows, from the top depth ('row' unused).
        previewRow = NO_VIEW_ROW;
        previewPlace = drop_place::END;
        frames(frame, body);
        marker = marker_in(band_at(last.max.y));
        REQUIRE(marker.has_value());
        CHECK(marker->min.x == doctest::Approx(4.0f + 6.0f).epsilon(0.1));
        // A row past the end shows nothing; nothing was ever dragged, dropped or selected.
        previewRow = 99;
        previewPlace = drop_place::BEFORE;
        frames(frame, body);
        CHECK_FALSE(marker_in(rect::at(math::vec2(0.0f, 0.0f), math::vec2(262.0f, 400.0f))).has_value());
        CHECK(tree.log.drops.empty());
        CHECK(tree.log.selects.empty());
        CHECK_FALSE(tree.dragSource.has_value());

        // While a row is dragged, the drag's marker shows and the preview's does not.
        previewRow = 2;
        previewPlace = drop_place::BEFORE;
        const math::vec2 from = row_of("Camera").centre();
        frame.set_mouse(from, false);
        frames(frame, body);
        frame.set_mouse(from, true);
        frames(frame, body);
        frame.set_mouse(from + math::vec2(0.0f, 12.0f), true);
        frames(frame, body);
        REQUIRE(tree.dragSource.has_value());
        frame.set_mouse(math::vec2(150.0f, board.max.y - 2.0f), true);
        frames(frame, body, 2);
        CHECK_FALSE(marker_in(band_at(state.min.y)).has_value());
        CHECK(marker_in(band_at(board.max.y)).has_value());
        frame.set_mouse(math::vec2(150.0f, board.max.y - 2.0f), false);
        frames(frame, body);
        REQUIRE(tree.log.drops.size() == 1);
        CHECK(tree.log.drops[0] == tree_drop{1, 4, drop_place::BEFORE});

        // After the first step() it asserts and is ignored.
        conjure::testing::expect_assert asserts = {};
        (void) frame.frame([&] {
            tree_view view("late", {.rows = tree.rows.size(), .size = math::vec2(262.0f, 100.0f)});
            while (view.step()) {
                view.preview_drop(0, drop_place::BEFORE);
                for (usize index = view.first(); index < view.last(); ++index) {
                    view.row(index, tree.rows[index]);
                }
            }
        });
        CHECK(asserts.count() >= 1);
    }

    TEST_CASE("tree_view - rename: the field takes the keyboard over the name, Enter commits, Escape reverts") {
        kit_test::kit_test_frame frame;
        enable_keyboard();
        tree_fixture tree;
        tree.rows = mockup_rows();
        const std::function<void()> body = [&] {
            tree.draw();
        };
        frames(frame, body, 2);
        tree.renameRow = 3;
        tree.renameText = "Board";
        tree.renameStart = true;
        frames(frame, body);
        CHECK(tree.log.rename.started);
        const std::vector<record_item> fields = items_of(frame, widget_kind::TEXT_FIELD);
        REQUIRE(fields.size() == 1);
        CHECK(active_id() == fields[0].id);
        const ImGuiInputTextState *state = ImGui::GetInputTextState(fields[0].id);
        REQUIRE(state != nullptr);
        CHECK(state->HasSelection());
        // The field covers the row from GAP_ICON_TEXT after the type icon's column (never touching the icon, 3.16.12)
        // to the fill's end.
        const record_item *row = item_with(frame, widget_kind::TREE_ROW, "Board");
        CHECK(row == nullptr);
        CHECK(fields[0].bounds.min.x == doctest::Approx(4.0f + 6.0f + 16.0f + 10.0f + 6.0f + 14.0f + 4.0f));
        CHECK(fields[0].bounds.height() == 22.0f);
        // While it is open the view's keys are the field's.
        CHECK_FALSE(tree.keyboard);
        kit_test::type_text("Grid");
        frames(frame, body);
        press(frame, ImGuiKey_Enter, body);
        CHECK(tree.log.rename.committed);
        CHECK(tree.renameText == "Grid");
        CHECK_FALSE(tree.renameRow.has_value());
        CHECK(tree.log.selects.empty());
        CHECK(tree.log.activates.empty());

        // Escape reverts: the text stays as it was.
        tree.log.clear();
        frames(frame, body, 2);
        tree.renameRow = 1;
        tree.renameText = "Camera";
        tree.renameStart = true;
        frames(frame, body);
        kit_test::type_text("Lens");
        frames(frame, body);
        press(frame, ImGuiKey_Escape, body);
        CHECK(tree.log.rename.cancelled);
        CHECK_FALSE(tree.log.rename.committed);
        CHECK(tree.renameText == "Camera");

        // A rename of a row that went away ends cancelled.
        tree.log.clear();
        tree.renameRow = 99;
        tree.renameStart = true;
        frames(frame, body);
        CHECK(tree.log.rename.cancelled);
        CHECK_FALSE(tree.renameRow.has_value());
    }

    TEST_CASE("tree_view - reveal scrolls a row far down into view and makes it the keyboard's row") {
        kit_test::kit_test_frame frame;
        tree_fixture tree;
        tree.count = 5000;
        const std::function<void()> body = [&] {
            tree.draw();
        };
        frames(frame, body, 2);
        tree.reveal = 4321;
        frames(frame, body, 3);
        CHECK(tree.cursor == 4321);
        const ImGuiWindow *window = view_window(frame, "tree");
        const f32 top = 4321.0f * 22.0f;
        CHECK(window->Scroll.y <= top);
        CHECK(window->Scroll.y + window->InnerRect.GetHeight() >= top + 22.0f);
        // Centred: about half the window above it.
        CHECK(std::abs((top - window->Scroll.y) - (window->InnerRect.GetHeight() - 22.0f) * 0.5f) <= 1.0f);
        // A row already shown is not scrolled to.
        const f32 scroll = window->Scroll.y;
        tree.reveal = 4322;
        frames(frame, body, 2);
        CHECK(view_window(frame, "tree")->Scroll.y == scroll);
        // Past the rows: nothing.
        tree.reveal = 5000;
        frames(frame, body, 2);
        CHECK(tree.cursor == 4322);
    }

    TEST_CASE("tree_view - disabled: no hover and no press, its rows in DISABLED_TEXT, a selected row framed") {
        kit_test::kit_test_frame frame;
        tree_fixture tree;
        tree.rows = mockup_rows();
        tree.disabled = true;
        tree.props.dragDrop = true;
        const std::function<void()> body = [&] {
            tree.draw();
        };
        frames(frame, body, 2);
        const math::vec2 camera = centre_of(frame, widget_kind::TREE_ROW, "Camera");
        frame.set_mouse(camera, false);
        frames(frame, body, 2);
        const record_item *row = item_with(frame, widget_kind::TREE_ROW, "Camera");
        REQUIRE(row != nullptr);
        CHECK(row->fill == colour_token::CLEAR);
        CHECK(row->text == colour_token::DISABLED_TEXT);
        CHECK(row->has(item_state_flags::DISABLED));
        click(frame, camera, body);
        wait(frame, body);
        CHECK(tree.log.selects.empty());
        const record_item *selected = item_with(frame, widget_kind::TREE_ROW, "Cell (19)");
        REQUIRE(selected != nullptr);
        CHECK(selected->fill == colour_token::CONTROL);
        CHECK(selected->line == colour_token::DISABLED_LINE);
        CHECK(selected->text == colour_token::DISABLED_TEXT);
        const ImDrawList &list = *view_window(frame, "tree")->DrawList;
        CHECK(vertices_in(list, colour_of(frame, colour_token::ACCENT_TEXT), selected->bounds) == 0);
        CHECK(vertices_in(list, colour_of(frame, colour_token::PERSIST), selected->bounds) == 0);
    }

    TEST_CASE("tree_view - every row's id is unique in the view and stays the same from frame to frame") {
        kit_test::kit_test_frame frame;
        tree_fixture tree;
        tree.rows = mockup_rows();
        const std::function<void()> body = [&] {
            tree.draw();
        };
        frames(frame, body, 2);
        std::vector<u32> first = {};
        std::set<u32> unique = {};
        for (const record_item &item : items_of(frame, widget_kind::TREE_ROW)) {
            CHECK(item.id != 0);
            first.push_back(item.id);
            unique.insert(item.id);
        }
        CHECK(unique.size() == first.size());
        frames(frame, body);
        std::vector<u32> second = {};
        for (const record_item &item : items_of(frame, widget_kind::TREE_ROW)) {
            second.push_back(item.id);
        }
        CHECK(first == second);
    }

    TEST_CASE("tree_view - steady frames allocate nothing, hovered, selected and scrolled, at 100k rows") {
        kit_test::kit_test_frame frame;
        enable_keyboard();
        tree_fixture tree;
        tree.count = 100000;
        tree.props.multiSelect = true;
        tree.props.dragDrop = true;
        const std::function<void()> body = [&] {
            tree.draw();
        };
        frames(frame, body, 2);
        click(frame, math::vec2(100.0f, 33.0f), body);
        press(frame, ImGuiKey_End, body);
        frame.set_mouse(math::vec2(100.0f, 300.0f), false);
        frames(frame, body, 4);
        CONJURE_CHECK_NO_ALLOCATIONS((void) frame.frame(body));
    }

    /*=======================================================================*/
    // List view

    TEST_CASE("list_view - log lines: LOG at 19 px on the panel, the level coloured by tone, WARN in playText") {
        kit_test::kit_test_frame frame;
        list_fixture list;
        list.props.look = list_look::LOG;
        list.lines = {
            log_line{"12:02:41.118", "engine", "startup scene 'grid_sweeper.scene.json'", core::log_level::INFO},
            log_line{"12:03:14.508", "audio", "clip 'audio/flag.ogg' not imported yet", core::log_level::WARN},
            log_line{"12:03:15.000", "editor", "persist failed", core::log_level::ERR},
            log_line{"12:03:16.000", "jobs", "worker 3 idle", core::log_level::DEBUG},
        };
        list.props.size = math::vec2(653.0f, 200.0f);
        const std::function<void()> body = [&] {
            list.draw();
        };
        frames(frame, body, 2);
        const std::vector<record_item> rows = items_of(frame, widget_kind::LOG_ROW);
        REQUIRE(rows.size() == 4);
        CHECK(rows[0].bounds.height() == 19.0f);
        CHECK(rows[1].bounds.min.y == 19.0f);
        CHECK(rows[0].role == type_role::LOG);
        CHECK(rows[0].text == colour_token::BODY_TEXT);
        CHECK(rows[1].text == colour_token::PLAY_TEXT);
        CHECK(rows[2].text == colour_token::ERR);
        CHECK(rows[3].text == colour_token::MUTED);
        CHECK(frame.kit().record().text_of(rows[1]) ==
          "12:03:14.508 WARN audio clip 'audio/flag.ogg' not imported yet");
        CHECK_FALSE(rows[0].has(item_state_flags::INTERACTIVE));
        // The lines lie on the panel (3.16.12, the owner's render): the view paints no fill under its window.
        const record_item *view = frame.kit().record().find("log");
        REQUIRE(view != nullptr);
        CHECK(view->fill == colour_token::CLEAR);
        const ImGuiWindow *kitWindow = ImGui::FindWindowByName("Kit");
        REQUIRE(kitWindow != nullptr);
        CHECK(vertices_in(*kitWindow->DrawList, colour_of(frame, colour_token::SUNKEN), view->bounds) == 0);
        // Without the time column the lines start at the level.
        list.props.showTime = false;
        frames(frame, body);
        CHECK(frame.kit().record().text_of(items_of(frame, widget_kind::LOG_ROW)[1]) ==
          "WARN audio clip 'audio/flag.ogg' not imported yet");
    }

    TEST_CASE("list_view - a message cut by its column ends in an ellipsis and shows whole in a tooltip") {
        kit_test::kit_test_frame frame;
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        list_fixture list;
        list.props.look = list_look::LOG;
        list.props.size = math::vec2(400.0f, 100.0f);
        const std::string message = "client 'grid-sweeper-agent' sent play.persist GameState script.mines and more";
        list.lines = {
            log_line{"12:03:20.211", "ai", message, core::log_level::INFO},
            log_line{"12:03:20.300", "ai", "short", core::log_level::INFO},
        };
        const std::function<void()> body = [&] {
            list.draw();
        };
        frames(frame, body, 2);
        const std::vector<record_item> rows = items_of(frame, widget_kind::LOG_ROW);
        REQUIRE(rows.size() == 2);
        // Resting on the cut line shows the message whole after ImGui's tooltip delay.
        frame.set_mouse(rows[0].bounds.centre(), false);
        frames(frame, body, 40);
        bool shown = false;
        for (const record_item &item : frame.kit().record().items()) {
            if (item.kind == widget_kind::LABEL && frame.kit().record().text_of(item) == message) {
                shown = true;
            }
        }
        CHECK(shown);
        // On a line that fits, none.
        frame.set_mouse(rows[1].bounds.centre(), false);
        frames(frame, body, 40);
        usize labels = 0;
        for (const record_item &item : frame.kit().record().items()) {
            labels += item.kind == widget_kind::LABEL ? 1 : 0;
        }
        CHECK(labels == 0);
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("list_view - #422 a pressable log line shows the pointer and tells of its click, the others neither") {
        kit_test::kit_test_frame frame;
        list_fixture list;
        list.props.look = list_look::LOG;
        list.props.size = math::vec2(600.0f, 100.0f);
        list.lines = {
            log_line{.category = "CS1002", .message = "Swing.cs(3,1): ; expected", .pressable = true},
            log_line{.category = "MSB1", .message = "no file"},
        };
        const std::function<void()> body = [&] {
            list.draw();
        };
        frames(frame, body, 2);
        const rect first = items_of(frame, widget_kind::LOG_ROW)[0].bounds;
        const rect second = items_of(frame, widget_kind::LOG_ROW)[1].bounds;
        CHECK(items_of(frame, widget_kind::LOG_ROW)[0].fill == colour_token::CLEAR);
        frame.set_mouse(first.centre(), false);
        frames(frame, body, 2);
        CHECK(items_of(frame, widget_kind::LOG_ROW)[0].fill == colour_token::GHOST_HOVERED);
        CHECK_FALSE(list.pressed.has_value());
        click(frame, first.centre(), body);
        CHECK(list.pressed == std::optional<usize>(0));
        list.pressed.reset();
        // The second click of a double click does not tell again.
        click(frame, first.centre(), body);
        CHECK_FALSE(list.pressed.has_value());
        click(frame, second.centre(), body);
        CHECK_FALSE(list.pressed.has_value());
        CHECK(items_of(frame, widget_kind::LOG_ROW)[1].fill == colour_token::CLEAR);
    }

    TEST_CASE("list_view - #554 a selected log line reads in one ink, and its note stands at its end") {
        kit_test::kit_test_frame frame;
        // The bundled fonts, so the texts' glyphs are drawn.
        const std::array<std::filesystem::path, 1> folders = {editor_test::bundled_font_folder()};
        CONJURE_REQUIRE_OK(frame.kit().type().try_rebuild(kit_test::builtin("Midnight"), 1.0f, folders));
        list_fixture list = resizable_log(600.0f);
        constexpr std::string_view LONG = "a message that reaches far past the end of this row, whatever its font is";
        list.lines.assign(2, log_line{"12:02:41.118", "physics", LONG, core::log_level::ERR});
        list.lines[1].selected = true;
        for (log_line &line : list.lines) {
            line.pressable = true;
        }
        const std::function<void()> body = [&] {
            list.draw();
        };
        frames(frame, body, 2);
        std::vector<record_item> rows = items_of(frame, widget_kind::LOG_ROW);
        REQUIRE(rows.size() == 2);
        CHECK(rows[0].text == colour_token::ERR);
        CHECK(rows[1].text == colour_token::ACCENT_TEXT);
        CHECK(rows[1].fill == colour_token::ACCENT_SOFT);
        const ImDrawList &drawn = *view_window(frame, "log")->DrawList;
        for (const colour_token quiet : {colour_token::FAINT, colour_token::ERR, colour_token::MUTED}) {
            CAPTURE(to_string(quiet));
            CHECK(bounds_in(drawn, colour_of(frame, quiet), rows[0].bounds).has_value());
            CHECK_FALSE(bounds_in(drawn, colour_of(frame, quiet), rows[1].bounds).has_value());
        }
        // The note takes its room from the message, at the row's end.
        const auto message = bounds_in(drawn, colour_of(frame, colour_token::ERR), rows[0].bounds);
        list.lines[0].note = "Not in this scene";
        frames(frame, body, 2);
        rows = items_of(frame, widget_kind::LOG_ROW);
        CHECK(frame.kit().record().text_of(rows[0]).find("Not in this scene") != std::string_view::npos);
        const ImDrawList &noted = *view_window(frame, "log")->DrawList;
        const auto shorter = bounds_in(noted, colour_of(frame, colour_token::ERR), rows[0].bounds);
        const auto note = bounds_in(noted, colour_of(frame, colour_token::STRONG), rows[0].bounds);
        REQUIRE(message.has_value());
        REQUIRE(shorter.has_value());
        REQUIRE(note.has_value());
        CHECK(shorter->max.x < note->min.x);
        // Clear of the overlay scrollbar.
        CHECK(note->max.x < rows[0].bounds.max.x - 18.0f);
        CHECK(note->max.x > message->max.x - 24.0f);
    }

    TEST_CASE("list_view - follow keeps the view at its bottom as lines are added, until the user scrolls up") {
        kit_test::kit_test_frame frame;
        list_fixture list;
        list.props.look = list_look::LOG;
        list.props.follow = true;
        list.props.size = math::vec2(400.0f, 190.0f);
        list.lines.assign(40, log_line{"12:00:00.000", "game", "tick", core::log_level::INFO});
        const std::function<void()> body = [&] {
            list.draw();
        };
        frames(frame, body, 3);
        const ImGuiWindow *window = view_window(frame, "log");
        CHECK(window->ScrollMax.y > 0.0f);
        CHECK(window->Scroll.y == doctest::Approx(window->ScrollMax.y));
        // More lines: it follows.
        list.lines.resize(60, log_line{"12:00:01.000", "game", "tock", core::log_level::INFO});
        frames(frame, body, 3);
        window = view_window(frame, "log");
        CHECK(window->Scroll.y == doctest::Approx(60.0f * 19.0f - window->InnerRect.GetHeight()));
        CHECK(list.atBottom);
        // The user scrolls up: it stays where they put it as lines come in.
        frame.set_mouse(math::vec2(200.0f, 100.0f), false);
        frames(frame, body);
        ImGui::GetIO().AddMouseWheelEvent(0.0f, 3.0f);
        frames(frame, body, 2);
        const f32 held = view_window(frame, "log")->Scroll.y;
        CHECK(held < view_window(frame, "log")->ScrollMax.y);
        CHECK_FALSE(list.atBottom);
        list.lines.resize(80, log_line{"12:00:02.000", "game", "tick", core::log_level::INFO});
        frames(frame, body, 3);
        CHECK(view_window(frame, "log")->Scroll.y == doctest::Approx(held));
        // Back at the bottom, it follows again.
        ImGui::GetIO().AddMouseWheelEvent(0.0f, -100.0f);
        frames(frame, body, 2);
        list.lines.resize(90, log_line{"12:00:03.000", "game", "tock", core::log_level::INFO});
        frames(frame, body, 3);
        window = view_window(frame, "log");
        CHECK(window->Scroll.y == doctest::Approx(window->ScrollMax.y));
        // Without follow it stays put.
        list.props.follow = false;
        ImGui::GetIO().AddMouseWheelEvent(0.0f, 2.0f);
        frames(frame, body, 2);
        const f32 still = view_window(frame, "log")->Scroll.y;
        list.lines.resize(100, log_line{"12:00:04.000", "game", "tick", core::log_level::INFO});
        frames(frame, body, 3);
        CHECK(view_window(frame, "log")->Scroll.y == doctest::Approx(still));
    }

    TEST_CASE("list_view - history entries press, the current one selected, an undone one dimmed and muted hovered") {
        kit_test::kit_test_frame frame;
        list_fixture list;
        list.props.look = list_look::HISTORY;
        list.props.size = math::vec2(300.0f, 200.0f);
        list.entries = {
            history_entry{.label = "Create Entity", .detail = "inspector"},
            history_entry{.label = "Move Cell (19)", .detail = "gizmo drag", .current = true},
            history_entry{.label = "Rename Board", .detail = "AI client", .undone = true},
        };
        const std::function<void()> body = [&] {
            list.draw();
        };
        frames(frame, body, 2);
        std::vector<record_item> rows = items_of(frame, widget_kind::HISTORY_ROW);
        REQUIRE(rows.size() == 3);
        CHECK(rows[0].bounds.height() == 22.0f);
        CHECK(rows[0].fill == colour_token::CLEAR);
        CHECK(rows[0].text == colour_token::BODY_TEXT);
        CHECK(rows[1].fill == colour_token::ACCENT_SOFT);
        CHECK(rows[1].text == colour_token::ACCENT_TEXT);
        CHECK(rows[2].text == colour_token::DIMMED_TEXT);
        CHECK(frame.kit().record().text_of(rows[1]) == "Move Cell (19) gizmo drag");
        frame.set_mouse(rows[2].bounds.centre(), false);
        frames(frame, body, 2);
        rows = items_of(frame, widget_kind::HISTORY_ROW);
        CHECK(rows[2].fill == colour_token::GHOST_HOVERED);
        CHECK(rows[2].text == colour_token::MUTED);
        click(frame, rows[2].bounds.centre(), body);
        REQUIRE(list.pressed.has_value());
        CHECK(*list.pressed == 2);
        // Disabled (the stack frozen during play), nothing presses.
        list.pressed.reset();
        const std::function<void()> frozen = [&] {
            const disabled_scope off(true);
            list.draw();
        };
        wait(frame, frozen);
        click(frame, rows[0].bounds.centre(), frozen);
        CHECK_FALSE(list.pressed.has_value());
        CHECK(items_of(frame, widget_kind::HISTORY_ROW)[0].text == colour_token::DISABLED_TEXT);
    }

    TEST_CASE("regression - phase5 images K an undone entry's detail dims with its label, never brighter than it") {
        kit_test::kit_test_frame frame;
        // The bundled fonts, so the texts' glyphs are drawn.
        const std::array<std::filesystem::path, 1> folders = {editor_test::bundled_font_folder()};
        CONJURE_REQUIRE_OK(frame.kit().type().try_rebuild(kit_test::builtin("Midnight"), 1.0f, folders));
        list_fixture list;
        list.props.look = list_look::HISTORY;
        list.props.size = math::vec2(300.0f, 200.0f);
        list.entries = {
            history_entry{.label = "Create Entity", .detail = "Editor", .current = true},
            history_entry{.label = "Rename Board", .detail = "Agent 2", .undone = true},
        };
        const std::function<void()> body = [&] {
            list.draw();
        };
        frames(frame, body, 2);
        const std::vector<record_item> rows = items_of(frame, widget_kind::HISTORY_ROW);
        REQUIRE(rows.size() == 2);
        const ImDrawList &drawn = *view_window(frame, "history")->DrawList;
        // The detail lies right-aligned in the row's right half: the applied entry's in muted (accentText on its
        // selected fill), the undone one's in the label's DIMMED_TEXT, with no muted ink left there.
        const auto right_half = [](const record_item &row) {
            return rect{math::vec2(row.bounds.centre().x, row.bounds.min.y), row.bounds.max};
        };
        CHECK(bounds_in(drawn, colour_of(frame, colour_token::ACCENT_TEXT), right_half(rows[0])).has_value());
        CHECK(bounds_in(drawn, colour_of(frame, colour_token::DIMMED_TEXT), right_half(rows[1])).has_value());
        CHECK_FALSE(bounds_in(drawn, colour_of(frame, colour_token::MUTED), right_half(rows[1])).has_value());
        // Under the pointer both take muted, as a dimmed label does on a stepped fill.
        frame.set_mouse(rows[1].bounds.centre(), false);
        frames(frame, body, 2);
        CHECK(bounds_in(drawn, colour_of(frame, colour_token::MUTED), right_half(rows[1])).has_value());
        CHECK_FALSE(bounds_in(drawn, colour_of(frame, colour_token::DIMMED_TEXT), right_half(rows[1])).has_value());
    }

    TEST_CASE("list_view - 100k lines submit only the shown ones, reveal scrolls, steady frames allocate nothing") {
        kit_test::kit_test_frame frame;
        list_fixture list;
        list.props.look = list_look::LOG;
        list.props.follow = true;
        list.lines.assign(100000, log_line{"12:00:00.000", "game", "tick", core::log_level::INFO});
        const std::function<void()> body = [&] {
            list.draw();
        };
        frames(frame, body, 3);
        // 600 px show 32 lines of 19 (the last cut); following, the last one shows.
        CHECK(list.drawn <= 33);
        CHECK(list.drawn >= 32);
        CONJURE_CHECK_NO_ALLOCATIONS((void) frame.frame(body));
        list.props.follow = false;
        list.reveal = 500;
        frames(frame, body, 3);
        const ImGuiWindow *window = view_window(frame, "log");
        CHECK(window->Scroll.y <= 500.0f * 19.0f);
        CHECK(window->Scroll.y + window->InnerRect.GetHeight() >= 501.0f * 19.0f);
    }

    /*=======================================================================*/
    // Table view

    TEST_CASE("table_view - a 24 px header in CAPTION faint over 30 px rows with line rules, on the template") {
        kit_test::kit_test_frame frame(TABLE_DISPLAY);
        load_fonts(frame);
        table_fixture table;
        table.props.size = math::vec2(946.0f, 300.0f);
        const std::function<void()> body = [&] {
            table.draw();
        };
        frames(frame, body, 2);
        const std::vector<record_item> headers = items_of(frame, widget_kind::TABLE_HEADER);
        // Five cells and the grips of the two resizable fixed columns.
        REQUIRE(headers.size() == 7);
        CHECK(headers[0].bounds == rect{math::vec2(10.0f, 0.0f), math::vec2(160.0f, 23.0f)});
        CHECK(headers[0].role == type_role::CAPTION);
        CHECK(headers[0].text == colour_token::FAINT);
        CHECK(frame.kit().record().text_of(headers[0]) == "Entity");
        const std::vector<record_item> rows = items_of(frame, widget_kind::TABLE_ROW);
        REQUIRE(rows.size() == 4);
        CHECK(rows[0].bounds.min.y == 24.0f);
        CHECK(rows[0].bounds.height() == 30.0f);
        CHECK(rows[1].bounds.min.y == 54.0f);
        CHECK(rows[0].line == colour_token::LINE);
        CHECK(frame.kit().record().text_of(rows[0]) ==
          "Cell (19) transform.position (-1.5, -0.5, 0)  ->  (-1.25, -0.5, 0) gizmo drag");
        // The rules: under the header and at each row's foot.
        const ImGuiWindow *kitWindow = ImGui::FindWindowByName("Kit");
        REQUIRE(kitWindow != nullptr);
        const rect underHeader = rect::at(math::vec2(0.0f, 20.0f), math::vec2(946.0f, 4.0f));
        const theme_colour line = colour_of(frame, colour_token::LINE);
        const std::optional<rect> rule = bounds_in(*kitWindow->DrawList, line, underHeader);
        REQUIRE(rule.has_value());
        CHECK(rule->min.y == 23.0f);
        const ImDrawList &list = *view_window(frame, "pins")->DrawList;
        const rect underRow = rect::at(math::vec2(0.0f, 50.0f), math::vec2(946.0f, 6.0f));
        const std::optional<rect> rowRule = bounds_in(list, line, underRow);
        REQUIRE(rowRule.has_value());
        CHECK(rowRule->min.y == 53.0f);
        // The edit column's runs: before faint, after persist.
        CHECK(vertices_in(list, colour_of(frame, colour_token::PERSIST), rows[0].bounds) > 0);
        CHECK(vertices_in(list, colour_of(frame, colour_token::FAINT), rows[0].bounds) > 0);
    }

    TEST_CASE("table_view - a click on a sortable header sorts ascending then descending, known from the next frame") {
        kit_test::kit_test_frame frame(TABLE_DISPLAY);
        table_fixture table;
        table.props.size = math::vec2(946.0f, 300.0f);
        table.props.sort = table_sort{1, sort_direction::DESCENDING};
        const std::function<void()> body = [&] {
            table.draw();
        };
        frames(frame, body, 2);
        CHECK(table.sort == table_sort{1, sort_direction::DESCENDING});
        CHECK_FALSE(table.sortChanged);
        const std::vector<record_item> headers = items_of(frame, widget_kind::TABLE_HEADER);
        REQUIRE(headers.size() == 7);
        CHECK(headers[2].text == colour_token::MUTED);      // the sorted column's header reads stronger
        CHECK(headers[0].text == colour_token::FAINT);
        // The header takes the click as the frame ends: the table sorts by it from the next frame.
        click(frame, headers[0].bounds.centre(), body);
        CHECK(table.sort == table_sort{1, sort_direction::DESCENDING});
        frames(frame, body);
        CHECK(table.sort == table_sort{0, sort_direction::ASCENDING});
        CHECK(table.sortChanged);
        frames(frame, body);
        CHECK_FALSE(table.sortChanged);
        // Again on the same column: descending.
        wait(frame, body);
        click(frame, headers[0].bounds.centre(), body);
        frames(frame, body);
        CHECK(table.sort == table_sort{0, sort_direction::DESCENDING});
        CHECK(table.sortChanged);
        // A column that does not sort takes no click.
        wait(frame, body);
        const record_item *edit = item_with(frame, widget_kind::TABLE_HEADER, "Edit, before to now");
        REQUIRE(edit != nullptr);
        const record_item cell = *edit;
        CHECK_FALSE(cell.has(item_state_flags::INTERACTIVE));
        click(frame, cell.bounds.centre(), body);
        frames(frame, body);
        CHECK(table.sort == table_sort{0, sort_direction::DESCENDING});
        CHECK_FALSE(table.sortChanged);
    }

    TEST_CASE("table_view - a drag of a resizable column's grip resizes it, a double click gives its track back") {
        kit_test::kit_test_frame frame(TABLE_DISPLAY);
        table_fixture table;
        table.props.size = math::vec2(946.0f, 300.0f);
        const std::function<void()> body = [&] {
            table.draw();
        };
        frames(frame, body, 2);
        const std::vector<record_item> grips = all_grips(frame);
        REQUIRE(grips.size() == 2);
        const record_item grip = grips[0];
        CHECK(grip.bounds == rect{math::vec2(160.0f, 0.0f), math::vec2(170.0f, 24.0f)});
        const math::vec2 from = grip.bounds.centre();
        frame.set_mouse(from, false);
        frames(frame, body, 2);
        frame.set_mouse(from, true);
        frames(frame, body);
        frame.set_mouse(from + math::vec2(40.0f, 0.0f), true);
        frames(frame, body, 2);
        frame.set_mouse(from + math::vec2(40.0f, 0.0f), false);
        frames(frame, body, 2);
        std::vector<record_item> headers = items_of(frame, widget_kind::TABLE_HEADER);
        CHECK(headers[0].bounds.width() == doctest::Approx(190.0f));
        CHECK(items_of(frame, widget_kind::TABLE_ROW)[0].bounds.width() > 0.0f);
        // Never narrower than TABLE_MIN_COLUMN.
        wait(frame, body);
        const math::vec2 moved = all_grips(frame)[0].bounds.centre();
        frame.set_mouse(moved, false);
        frames(frame, body, 2);
        frame.set_mouse(moved, true);
        frames(frame, body);
        frame.set_mouse(moved - math::vec2(400.0f, 0.0f), true);
        frames(frame, body, 2);
        frame.set_mouse(moved - math::vec2(400.0f, 0.0f), false);
        frames(frame, body, 2);
        headers = items_of(frame, widget_kind::TABLE_HEADER);
        CHECK(headers[0].bounds.width() == doctest::Approx(TABLE_MIN_COLUMN));
        // A double click on the grip gives the column its track again.
        wait(frame, body);
        const math::vec2 back = all_grips(frame)[0].bounds.centre();
        click(frame, back, body);
        click(frame, back, body);
        frames(frame, body, 2);
        CHECK(items_of(frame, widget_kind::TABLE_HEADER)[0].bounds.width() == doctest::Approx(150.0f));
    }

    TEST_CASE("table_view - a persist scope seeds a column's width from the width store, which hears of it once at "
              "the release and at a reset (#352)") {
        kit_test::kit_test_frame frame(TABLE_DISPLAY);
        std::vector<std::pair<std::string, std::optional<f32>>> told = {};
        std::vector<std::string> asked = {};
        frame.kit().set_widths({
          .find = [&asked](std::string_view key) {
              asked.emplace_back(key);
              return key == "table:pins/Entity" ? std::optional<f32>(190.0f) : std::nullopt;
          },
          .remember = [&told](std::string_view key, std::optional<f32> width) {
              CHECK((!width.has_value() || !ImGui::IsMouseDown(ImGuiMouseButton_Left)));  // never during a drag
              told.emplace_back(key, width);
          },
        });
        table_fixture table;
        table.props.size = math::vec2(946.0f, 300.0f);
        table.props.persistScope = "table:pins";
        const std::function<void()> body = [&] {
            table.draw();
        };
        frames(frame, body, 2);
        CHECK(items_of(frame, widget_kind::TABLE_HEADER)[0].bounds.width() == doctest::Approx(190.0f));
        const math::vec2 from = all_grips(frame)[0].bounds.centre();
        drag_by(frame, from, math::vec2(20.0f, 0.0f), body);
        REQUIRE(told.size() == 1);
        CHECK(told[0].first == "table:pins/Entity");
        CHECK(told[0].second.value_or(0.0f) == doctest::Approx(210.0f));
        wait(frame, body);
        const math::vec2 back = all_grips(frame)[0].bounds.centre();
        click(frame, back, body);
        click(frame, back, body);
        frames(frame, body, 2);
        CHECK(items_of(frame, widget_kind::TABLE_HEADER)[0].bounds.width() == doctest::Approx(150.0f));
        REQUIRE(told.size() == 2);
        CHECK(told[1] == std::pair<std::string, std::optional<f32>>("table:pins/Entity", std::nullopt));
        CHECK(asked == std::vector<std::string>{"table:pins/Entity", "table:pins/Changed by"});
        // A repeated or empty header names no key: such a column's width lasts for the session only.
        table.key = "twins";
        table.columns[3].header = "Entity";
        table.columns[4].resizable = true;
        frames(frame, body, 2);
        CHECK(asked.size() == 2);
    }

    TEST_CASE("split_view - the divider drags the first pane's width, a double click resets it, the store keeps it") {
        kit_test::kit_test_frame frame(TABLE_DISPLAY);
        std::vector<std::pair<std::string, std::optional<f32>>> told = {};
        frame.kit().set_widths({
          .find = [](std::string_view key) {
              return key == "split:test/panes" ? std::optional<f32>(220.0f) : std::nullopt;
          },
          .remember = [&told](std::string_view key, std::optional<f32> width) {
              told.emplace_back(key, width);
          },
        });
        table_fixture table;
        f32 first = 0.0f;
        math::vec2 second = math::vec2(0.0f, 0.0f);
        math::vec2 start = math::vec2(0.0f, 0.0f);
        const std::function<void()> body = [&] {
            start = save_layout_state().cursor;
            split_view split("panes", {.width = 180.0f, .persistScope = "split:test"});
            first = split.first_width();
            split.second();
            second = save_layout_state().cursor;
            table.draw();
        };
        const auto divider = [&] {
            const record_item *item = frame.kit().record().find("divider");
            REQUIRE(item != nullptr);
            return item->bounds;
        };
        frames(frame, body, 2);
        // The width the store keeps, then the strip, then the second pane: its header and its rows both start there.
        CHECK(first == 220.0f);
        CHECK(divider().min.x == start.x + 220.0f);
        CHECK(second.x == divider().max.x);
        CHECK(second.y == start.y);
        REQUIRE_FALSE(items_of(frame, widget_kind::TABLE_ROW).empty());
        CHECK(items_of(frame, widget_kind::TABLE_ROW)[0].bounds.min.x == second.x);
        CHECK(items_of(frame, widget_kind::TABLE_HEADER)[0].bounds.min.x >= second.x);
        // Under the pointer: the resize pointer.
        frame.set_mouse(divider().centre(), false);
        frames(frame, body, 2);
        CHECK(ImGui::GetMouseCursor() == ImGuiMouseCursor_ResizeEW);
        drag_by(frame, divider().centre(), math::vec2(30.0f, 0.0f), body);
        CHECK(first == 250.0f);
        REQUIRE(told.size() == 1);
        CHECK(told[0] == std::pair<std::string, std::optional<f32>>("split:test/panes", 250.0f));
        // Never under its least, nor past what leaves the second pane its least.
        wait(frame, body);
        drag_by(frame, divider().centre(), math::vec2(-900.0f, 0.0f), body);
        CHECK(first == 100.0f);
        wait(frame, body);
        const math::vec2 back = divider().centre();
        click(frame, back, body);
        click(frame, back, body);
        frames(frame, body, 2);
        CHECK(first == 180.0f);
        CHECK_FALSE(told.back().second.has_value());
        // A click is no drag.
        const usize before = told.size();
        wait(frame, body);
        click(frame, divider().centre(), body);
        CHECK(told.size() == before);
        CHECK(first == 180.0f);
    }

    TEST_CASE("split_view - in a narrow window the second pane keeps its least, and the first gets its width back") {
        kit_test::kit_test_frame frame(TABLE_DISPLAY);
        f32 width = 900.0f;
        f32 first = 0.0f;
        f32 second = 0.0f;
        const std::function<void()> body = [&] {
            // The view fills a child window of the width the case gives.
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
            ImGui::BeginChild("host", ImVec2(width, 200.0f));
            ImGui::PopStyleVar();
            {
                split_view split("panes", {.width = 180.0f});
                first = split.first_width();
                split.second();
                second = ImGui::GetContentRegionAvail().x;
            }
            ImGui::EndChild();
        };
        frames(frame, body, 2);
        CHECK(first == 180.0f);
        // The first pane gives way so the second keeps its 200.
        width = 300.0f;
        frames(frame, body, 2);
        CHECK(first < 100.0f);
        CHECK(first > 0.0f);
        CHECK(second >= 200.0f);
        CHECK(second < 202.0f);
        // Too narrow for both: no first pane at all, never a negative width.
        width = 190.0f;
        frames(frame, body, 2);
        CHECK(first == 0.0f);
        CHECK(second > 0.0f);
        width = 900.0f;
        frames(frame, body, 2);
        CHECK(first == 180.0f);
    }

    TEST_CASE("table_view - toTop puts other rows at their top, icon_text draws an icon and the text beside it") {
        kit_test::kit_test_frame frame(TABLE_DISPLAY);
        bool toTop = false;
        usize firstShown = 0;
        const std::array<table_column, 1> columns = {{{.header = "Name", .track = {.kind = slot_kind::FILL}}}};
        const std::function<void()> body = [&] {
            table_view table("files", {
              .columns = columns,
              .rows = 200,
              .size = math::vec2(400.0f, 300.0f),
              .toTop = std::exchange(toTop, false),
            });
            bool first = true;
            while (table.step()) {
                for (usize index = table.first(); index < table.last(); ++index) {
                    if (std::exchange(first, false)) {
                        firstShown = index;
                    }
                    const table_row row(table, index);
                    row.icon_text(0, "asset.folder", "textures");
                }
            }
        };
        frames(frame, body, 2);
        REQUIRE_FALSE(items_of(frame, widget_kind::TABLE_ROW).empty());
        CHECK(frame.kit().record().text_of(items_of(frame, widget_kind::TABLE_ROW)[0]) == "textures");
        frame.set_mouse(items_of(frame, widget_kind::TABLE_ROW)[2].bounds.centre(), false);
        frames(frame, body, 2);
        ImGui::GetIO().AddMouseWheelEvent(0.0f, -20.0f);
        frames(frame, body, 3);
        CHECK(firstShown > 10);
        toTop = true;
        frames(frame, body, 2);
        CHECK(firstShown == 0);
    }

    TEST_CASE("table_view - a column after the FILL one drags by its leading edge, which follows the pointer") {
        // #327: the FILL column takes what the others leave, so a column after it keeps its trailing edge; its grip is
        // the boundary that moves (before it), and a drag moves that boundary with the pointer.
        kit_test::kit_test_frame frame(TABLE_DISPLAY);
        table_fixture table;
        table.props.size = math::vec2(946.0f, 300.0f);
        const std::function<void()> body = [&] {
            table.draw();
        };
        const auto changed_by = [&] {
            const record_item *cell = item_with(frame, widget_kind::TABLE_HEADER, "Changed by");
            REQUIRE(cell != nullptr);
            return cell->bounds;
        };
        frames(frame, body, 2);
        std::vector<record_item> grips = all_grips(frame);
        REQUIRE(grips.size() == 2);
        const rect before = changed_by();
        CHECK(before.width() == doctest::Approx(150.0f));
        // The grip is the gap before Changed by (after the FILL column), not the gap after it.
        CHECK(grips[1].bounds.max.x == before.min.x);
        CHECK(grips[1].bounds.width() == doctest::Approx(10.0f));
        // Dragged 40 px left: the boundary and the grip follow the pointer, Changed by is 40 px wider, its trailing
        // edge stays.
        const math::vec2 from = grips[1].bounds.centre();
        drag_by(frame, from, math::vec2(-40.0f, 0.0f), body);
        rect after = changed_by();
        CHECK(after.width() == doctest::Approx(190.0f));
        CHECK(after.min.x == doctest::Approx(before.min.x - 40.0f));
        CHECK(after.max.x == doctest::Approx(before.max.x));
        grips = all_grips(frame);
        CHECK(grips[1].bounds.centre().x == doctest::Approx(from.x - 40.0f));
        // Dragged 60 px right from there: 60 px narrower, the grip still under the pointer.
        wait(frame, body);
        const math::vec2 moved = grips[1].bounds.centre();
        drag_by(frame, moved, math::vec2(60.0f, 0.0f), body);
        after = changed_by();
        CHECK(after.width() == doctest::Approx(130.0f));
        CHECK(after.max.x == doctest::Approx(before.max.x));
        CHECK(all_grips(frame)[1].bounds.centre().x == doctest::Approx(moved.x + 60.0f));
        // Never narrower than TABLE_MIN_COLUMN; a double click gives the column its track again.
        wait(frame, body);
        drag_by(frame, all_grips(frame)[1].bounds.centre(), math::vec2(400.0f, 0.0f), body);
        CHECK(changed_by().width() == doctest::Approx(TABLE_MIN_COLUMN));
        CHECK(changed_by().max.x == doctest::Approx(before.max.x));
        wait(frame, body);
        const math::vec2 back = all_grips(frame)[1].bounds.centre();
        click(frame, back, body);
        click(frame, back, body);
        frames(frame, body, 2);
        CHECK(changed_by() == before);
    }

    TEST_CASE("table_view - a drag stops where the FILL column comes to TABLE_MIN_COLUMN, the last column in view") {
        // #327, narrow panels: a drag widens a column only by what the FILL column has over its least, so the columns
        // after it stay in view; there the grip stops and the pointer runs on, and a leading grip no longer widens its
        // column against the pointer.
        kit_test::kit_test_frame frame(TABLE_DISPLAY);
        table_fixture table;
        table.props.size = math::vec2(600.0f, 300.0f);
        const std::function<void()> body = [&] {
            table.draw();
        };
        // The header's cells (not its grips), in order: Entity, Value, Edit (FILL), Changed by and the action column.
        const auto cells = [&] {
            std::vector<rect> found = {};
            for (const record_item &item : items_of(frame, widget_kind::TABLE_HEADER)) {
                if (frame.kit().record().key_of(item) != "resize") {
                    found.push_back(item.bounds);
                }
            }
            REQUIRE(found.size() == 5);
            return found;
        };
        frames(frame, body, 2);
        const std::vector<rect> rest = cells();
        const f32 room = rest[2].width() - TABLE_MIN_COLUMN;
        REQUIRE(room > 10.0f);
        REQUIRE(room < 40.0f);
        // At rest the action column ends inside the table, one PAD_CONTROL from its edge.
        const f32 end = 600.0f - frame.kit().tokens().px(metric::PAD_CONTROL);
        CHECK(rest[4].max.x == doctest::Approx(end));
        REQUIRE(all_grips(frame).size() == 2);

        // Changed by's leading grip dragged 40 px left, past the FILL column's room: it follows the pointer only as
        // far as the room, then stops; the FILL column keeps TABLE_MIN_COLUMN and the action column stays in place.
        const math::vec2 from = all_grips(frame)[1].bounds.centre();
        drag_by(frame, from, math::vec2(-40.0f, 0.0f), body);
        std::vector<rect> now = cells();
        CHECK(now[3].width() == doctest::Approx(150.0f + room));
        CHECK(now[2].width() == doctest::Approx(TABLE_MIN_COLUMN));
        CHECK(now[4] == rest[4]);
        CHECK(all_grips(frame)[1].bounds.centre().x == doctest::Approx(from.x - room));
        // With the FILL column at its least, a further drag left leaves the grip and the column where they are.
        wait(frame, body);
        const math::vec2 stopped = all_grips(frame)[1].bounds.centre();
        drag_by(frame, stopped, math::vec2(-30.0f, 0.0f), body);
        now = cells();
        CHECK(now[3].width() == doctest::Approx(150.0f + room));
        CHECK(now[3].max.x == doctest::Approx(rest[3].max.x));
        CHECK(now[4] == rest[4]);
        CHECK(all_grips(frame)[1].bounds.centre().x == doctest::Approx(stopped.x));
        // Dragged 30 px right from there, the grip follows: the column narrows and the FILL column takes it.
        wait(frame, body);
        drag_by(frame, stopped, math::vec2(30.0f, 0.0f), body);
        now = cells();
        CHECK(now[3].width() == doctest::Approx(120.0f + room));
        CHECK(now[2].width() == doctest::Approx(TABLE_MIN_COLUMN + 30.0f));
        CHECK(all_grips(frame)[1].bounds.centre().x == doctest::Approx(stopped.x + 30.0f));

        // Entity's trailing grip dragged 100 px right: it takes the FILL column's 30 over its least and stops there,
        // the columns after it in view.
        wait(frame, body);
        const math::vec2 entity = all_grips(frame)[0].bounds.centre();
        drag_by(frame, entity, math::vec2(100.0f, 0.0f), body);
        now = cells();
        CHECK(now[0].width() == doctest::Approx(180.0f));
        CHECK(now[2].width() == doctest::Approx(TABLE_MIN_COLUMN));
        CHECK(now[4] == rest[4]);
        CHECK(all_grips(frame)[0].bounds.centre().x == doctest::Approx(entity.x + 30.0f));
        // Narrowing is not bounded by the room: back 60 px, the grip follows.
        wait(frame, body);
        const math::vec2 back = all_grips(frame)[0].bounds.centre();
        drag_by(frame, back, math::vec2(-60.0f, 0.0f), body);
        CHECK(cells()[0].width() == doctest::Approx(120.0f));
        CHECK(all_grips(frame)[0].bounds.centre().x == doctest::Approx(back.x - 60.0f));
    }

    TEST_CASE("table_view - narrowed after a drag, the FILL column keeps its least, the grips in view and dragging") {
        // #327, review S3: a column widened to its most in a wide table, then the table narrowed (a dock made
        // smaller). The FILL column keeps TABLE_MIN_COLUMN and every grip stays in the view, where it is dragged
        // again; the width dragged to comes back as the table widens.
        kit_test::kit_test_frame frame(TABLE_DISPLAY);
        table_fixture table;
        table.props.size = math::vec2(800.0f, 300.0f);
        const std::function<void()> body = [&] {
            table.draw();
        };
        const auto cells = [&] {
            std::vector<rect> found = {};
            for (const record_item &item : items_of(frame, widget_kind::TABLE_HEADER)) {
                if (frame.kit().record().key_of(item) != "resize") {
                    found.push_back(item.bounds);
                }
            }
            REQUIRE(found.size() == 5);
            return found;
        };
        const f32 pad = frame.kit().tokens().px(metric::PAD_CONTROL);
        frames(frame, body, 2);
        const f32 room = cells()[2].width() - TABLE_MIN_COLUMN;
        REQUIRE(room > 200.0f);
        // Entity's grip dragged right past the room: Entity takes all of it.
        drag_by(frame, all_grips(frame)[0].bounds.centre(), math::vec2(room + 50.0f, 0.0f), body);
        REQUIRE(cells()[0].width() == doctest::Approx(150.0f + room));
        REQUIRE(cells()[2].width() == doctest::Approx(TABLE_MIN_COLUMN));

        // Narrowed to 600: the table needs 200 more than it has, which Entity gives back; Edit keeps its least, the
        // action column ends at the table's padding and both grips lie inside the table.
        const auto narrowed = [&](f32 entity) {
            const std::vector<rect> now = cells();
            CHECK(now[2].width() == doctest::Approx(TABLE_MIN_COLUMN));
            CHECK(now[0].width() == doctest::Approx(entity));
            CHECK(now[4].max.x == doctest::Approx(600.0f - pad));
            const std::vector<record_item> grips = all_grips(frame);
            REQUIRE(grips.size() == 2);
            for (const record_item &grip : grips) {
                CHECK(grip.bounds.min.x >= 0.0f);
                CHECK(grip.bounds.max.x <= 600.0f);
            }
        };
        table.props.size = math::vec2(600.0f, 300.0f);
        wait(frame, body);
        narrowed(150.0f + room - 200.0f);
        // Widened again, the width dragged to is back.
        table.props.size = math::vec2(800.0f, 300.0f);
        frames(frame, body, 2);
        CHECK(cells()[0].width() == doctest::Approx(150.0f + room));
        CHECK(cells()[2].width() == doctest::Approx(TABLE_MIN_COLUMN));
        // Narrowed again, Entity's grip drags from where it is shown: 30 px left, it follows the pointer and Edit
        // takes the 30.
        table.props.size = math::vec2(600.0f, 300.0f);
        frames(frame, body, 2);
        narrowed(150.0f + room - 200.0f);
        const math::vec2 from = all_grips(frame)[0].bounds.centre();
        drag_by(frame, from, math::vec2(-30.0f, 0.0f), body);
        CHECK(cells()[0].width() == doctest::Approx(120.0f + room - 200.0f));
        CHECK(cells()[2].width() == doctest::Approx(TABLE_MIN_COLUMN + 30.0f));
        CHECK(all_grips(frame)[0].bounds.centre().x == doctest::Approx(from.x - 30.0f));
    }

    TEST_CASE("table_view - narrowed after two drags, a press moves no grip and a drag follows the pointer") {
        // #327, review C1R2-1 and C1R2-3: Entity and Value dragged wider, then the table narrowed, so both give width
        // back to keep Edit at its least. A press on any grip moves none of them; a drag of either moves its grip
        // with the pointer while held, the grips before it staying where they are, at 100 and 150 %.
        for (const f32 scale : SCALES) {
            CAPTURE(scale);
            kit_test::kit_test_frame frame(WIDE_DISPLAY);
            frame.kit().apply_theme(kit_test::builtin("Midnight"), scale);
            table_fixture table;
            table.columns[1].resizable = true;
            table.props.size = math::vec2(946.0f * scale, 300.0f);
            const std::function<void()> body = [&] {
                table.draw();
            };
            const f32 least = view_px(TABLE_MIN_COLUMN, frame.kit().tokens());
            frames(frame, body, 2);
            REQUIRE(all_grips(frame).size() == 3);
            drag_by(frame, all_grips(frame)[0].bounds.centre(), math::vec2(100.0f * scale, 0.0f), body);
            wait(frame, body);
            drag_by(frame, all_grips(frame)[1].bounds.centre(), math::vec2(100.0f * scale, 0.0f), body);
            wait(frame, body);
            REQUIRE(header_cells(frame)[0].width() == doctest::Approx(250.0f * scale));
            REQUIRE(header_cells(frame)[1].width() == doctest::Approx(270.0f * scale));

            // Narrowed: both dragged columns give back part of what they were widened by.
            table.props.size = math::vec2(650.0f * scale, 300.0f);
            frames(frame, body, 2);
            const std::vector<rect> narrow = header_cells(frame);
            REQUIRE(narrow[2].width() == doctest::Approx(least));
            REQUIRE(narrow[0].width() < 240.0f * scale);
            REQUIRE(narrow[0].width() > 160.0f * scale);
            REQUIRE(narrow[1].width() < 260.0f * scale);
            REQUIRE(narrow[1].width() > 180.0f * scale);
            const std::vector<f32> rest = centres_of(all_grips(frame));
            const f32 y = all_grips(frame)[0].bounds.centre().y;

            // A press on each grip, held and let go without moving: no grip moves.
            for (usize index = 0; index < rest.size(); ++index) {
                CAPTURE(index);
                const math::vec2 at(rest[index], y);
                hold_at(frame, at, body);
                check_grips(centres_of(all_grips(frame)), rest, 0.5f);
                let_go(frame, at, body);
                check_grips(centres_of(all_grips(frame)), rest, 0.5f);
                wait(frame, body);
            }

            // Value's grip dragged left: it follows the pointer while held, Entity's and Changed by's stay, and Edit
            // takes what Value gives.
            const math::vec2 value(rest[1], y);
            hold_at(frame, value, body);
            move_held(frame, value - math::vec2(30.0f * scale, 0.0f), body);
            check_grips(centres_of(all_grips(frame)), {rest[0], rest[1] - 30.0f * scale, rest[2]}, 1.0f);
            move_held(frame, value - math::vec2(50.0f * scale, 0.0f), body);
            check_grips(centres_of(all_grips(frame)), {rest[0], rest[1] - 50.0f * scale, rest[2]}, 1.0f);
            let_go(frame, value - math::vec2(50.0f * scale, 0.0f), body);
            check_grips(centres_of(all_grips(frame)), {rest[0], rest[1] - 50.0f * scale, rest[2]}, 1.0f);
            CHECK(std::abs(header_cells(frame)[2].width() - (least + 50.0f * scale)) <= 1.0f);

            // Entity's grip dragged left: it follows, Value's grip moves with it (Value keeps its width).
            wait(frame, body);
            drag_by(frame, math::vec2(rest[0], y), math::vec2(-20.0f * scale, 0.0f), body);
            check_grips(
              centres_of(all_grips(frame)),
              {rest[0] - 20.0f * scale, rest[1] - 70.0f * scale, rest[2]},
              1.0f
            );
        }
    }

    TEST_CASE("table_view - narrowed after one drag, a grip between an undragged column and FILL follows the pointer") {
        // #327, review C1R2-1: only Entity dragged wider, then the table narrowed, so Entity gives width back. Value's
        // grip, between Value and Edit (FILL), follows the pointer; Entity's boundary stays where it is.
        for (const f32 scale : SCALES) {
            CAPTURE(scale);
            kit_test::kit_test_frame frame(WIDE_DISPLAY);
            frame.kit().apply_theme(kit_test::builtin("Midnight"), scale);
            table_fixture table;
            table.columns[1].resizable = true;
            table.props.size = math::vec2(946.0f * scale, 300.0f);
            const std::function<void()> body = [&] {
                table.draw();
            };
            const f32 least = view_px(TABLE_MIN_COLUMN, frame.kit().tokens());
            frames(frame, body, 2);
            REQUIRE(all_grips(frame).size() == 3);
            drag_by(frame, all_grips(frame)[0].bounds.centre(), math::vec2(200.0f * scale, 0.0f), body);
            wait(frame, body);
            REQUIRE(header_cells(frame)[0].width() == doctest::Approx(350.0f * scale));
            table.props.size = math::vec2(650.0f * scale, 300.0f);
            frames(frame, body, 2);
            REQUIRE(header_cells(frame)[2].width() == doctest::Approx(least));
            REQUIRE(header_cells(frame)[0].width() < 340.0f * scale);
            REQUIRE(header_cells(frame)[1].width() == doctest::Approx(170.0f * scale));
            const std::vector<f32> rest = centres_of(all_grips(frame));
            const f32 y = all_grips(frame)[0].bounds.centre().y;

            const math::vec2 value(rest[1], y);
            hold_at(frame, value, body);
            check_grips(centres_of(all_grips(frame)), rest, 0.5f);
            move_held(frame, value - math::vec2(30.0f * scale, 0.0f), body);
            check_grips(centres_of(all_grips(frame)), {rest[0], rest[1] - 30.0f * scale, rest[2]}, 1.0f);
            move_held(frame, value - math::vec2(60.0f * scale, 0.0f), body);
            check_grips(centres_of(all_grips(frame)), {rest[0], rest[1] - 60.0f * scale, rest[2]}, 1.0f);
            let_go(frame, value - math::vec2(60.0f * scale, 0.0f), body);
            check_grips(centres_of(all_grips(frame)), {rest[0], rest[1] - 60.0f * scale, rest[2]}, 1.0f);
            CHECK(std::abs(header_cells(frame)[1].width() - 110.0f * scale) <= 1.0f);
            CHECK(std::abs(header_cells(frame)[2].width() - (least + 60.0f * scale)) <= 1.0f);
        }
    }

    TEST_CASE("table_view - narrowed after a drag, a click on a grip keeps the width dragged to for a wider table") {
        // #327, review C1R2-2: a click without movement writes nothing, so the width the user dragged to comes back
        // as the table widens again.
        for (const f32 scale : SCALES) {
            CAPTURE(scale);
            kit_test::kit_test_frame frame(WIDE_DISPLAY);
            frame.kit().apply_theme(kit_test::builtin("Midnight"), scale);
            table_fixture table;
            table.columns[1].resizable = true;
            table.props.size = math::vec2(946.0f * scale, 300.0f);
            const std::function<void()> body = [&] {
                table.draw();
            };
            frames(frame, body, 2);
            REQUIRE(all_grips(frame).size() == 3);
            drag_by(frame, all_grips(frame)[0].bounds.centre(), math::vec2(200.0f * scale, 0.0f), body);
            wait(frame, body);
            REQUIRE(header_cells(frame)[0].width() == doctest::Approx(350.0f * scale));
            table.props.size = math::vec2(650.0f * scale, 300.0f);
            frames(frame, body, 2);
            REQUIRE(header_cells(frame)[0].width() < 340.0f * scale);
            const std::vector<f32> rest = centres_of(all_grips(frame));
            click(frame, math::vec2(rest[0], all_grips(frame)[0].bounds.centre().y), body);
            frames(frame, body, 2);
            check_grips(centres_of(all_grips(frame)), rest, 0.5f);
            wait(frame, body);
            table.props.size = math::vec2(946.0f * scale, 300.0f);
            frames(frame, body, 2);
            CHECK(header_cells(frame)[0].width() == doctest::Approx(350.0f * scale));
        }
    }

    TEST_CASE("table_view - narrowed after two drags, a double click on a grip gives that column its track back") {
        // #327, review C1R2-1: the double click still resets in a narrowed table, the other dragged column keeping
        // the width it was dragged to for when the table widens.
        for (const f32 scale : SCALES) {
            CAPTURE(scale);
            kit_test::kit_test_frame frame(WIDE_DISPLAY);
            frame.kit().apply_theme(kit_test::builtin("Midnight"), scale);
            table_fixture table;
            table.columns[1].resizable = true;
            table.props.size = math::vec2(946.0f * scale, 300.0f);
            const std::function<void()> body = [&] {
                table.draw();
            };
            const f32 least = view_px(TABLE_MIN_COLUMN, frame.kit().tokens());
            frames(frame, body, 2);
            REQUIRE(all_grips(frame).size() == 3);
            drag_by(frame, all_grips(frame)[0].bounds.centre(), math::vec2(100.0f * scale, 0.0f), body);
            wait(frame, body);
            drag_by(frame, all_grips(frame)[1].bounds.centre(), math::vec2(100.0f * scale, 0.0f), body);
            wait(frame, body);
            table.props.size = math::vec2(650.0f * scale, 300.0f);
            frames(frame, body, 2);
            REQUIRE(header_cells(frame)[0].width() < 240.0f * scale);
            const math::vec2 entity = all_grips(frame)[0].bounds.centre();
            click(frame, entity, body);
            click(frame, entity, body);
            frames(frame, body, 2);
            CHECK(header_cells(frame)[0].width() == doctest::Approx(150.0f * scale));
            CHECK(header_cells(frame)[2].width() == doctest::Approx(least));
            wait(frame, body);
            table.props.size = math::vec2(946.0f * scale, 300.0f);
            frames(frame, body, 2);
            CHECK(header_cells(frame)[0].width() == doctest::Approx(150.0f * scale));
            CHECK(header_cells(frame)[1].width() == doctest::Approx(270.0f * scale));
        }
    }

    TEST_CASE("table_view - #538 in a narrow table the edges follow the pointer and stop at the FILL column's least") {
        for (const f32 scale : SCALES) {
            CAPTURE(scale);
            kit_test::kit_test_frame frame(WIDE_DISPLAY);
            frame.kit().apply_theme(kit_test::builtin("Midnight"), scale);
            f32 width = 400.0f * scale;
            const std::function<void()> body = [&] {
                table_view table("assets", {.columns = ASSET_COLUMNS, .rows = 2, .size = math::vec2(width, 300.0f)});
                while (table.step()) {
                    for (usize index = table.first(); index < table.last(); ++index) {
                        const table_row row(table, index, {});
                        row.text(0, "BoardView.cs");
                    }
                }
            };
            const auto check_widths = [&](f32 name, f32 type, f32 status) {
                std::vector<f32> cells = {};
                for (const record_item &item : frame.kit().record().items()) {
                    if (item.kind == widget_kind::TABLE_HEADER && frame.kit().record().key_of(item) != "resize") {
                        cells.push_back(item.bounds.width() / scale);
                    }
                }
                CAPTURE(name);
                check_grips(cells, {name, type, status}, 1.0f);
            };
            frames(frame, body, 2);
            check_widths(160.0f, 136.0f, 64.0f);
            REQUIRE(all_grips(frame).size() == 2);
            const std::vector<f32> rest = centres_of(all_grips(frame));
            const f32 y = all_grips(frame)[0].bounds.centre().y;

            // A press on either edge, let go without moving, keeps every full width for a wider table.
            for (const f32 edge : rest) {
                hold_at(frame, math::vec2(edge, y), body);
                check_grips(centres_of(all_grips(frame)), rest, 0.5f);
                let_go(frame, math::vec2(edge, y), body);
                wait(frame, body);
            }
            width = 700.0f * scale;
            frames(frame, body, 2);
            check_widths(370.0f, 180.0f, 110.0f);
            width = 400.0f * scale;
            frames(frame, body, 2);

            // Type's edge dragged right: it follows the pointer while held, Name takes what Type gives, and Status
            // stays as it is shown, also once the table is wider.
            const math::vec2 type(rest[0], y);
            hold_at(frame, type, body);
            for (const f32 by : {10.0f, 30.0f}) {
                move_held(frame, type + math::vec2(by * scale, 0.0f), body);
                check_grips(centres_of(all_grips(frame)), {rest[0] + by * scale, rest[1]}, 1.0f);
            }
            let_go(frame, type + math::vec2(30.0f * scale, 0.0f), body);
            check_widths(190.0f, 106.0f, 64.0f);
            wait(frame, body);
            width = 700.0f * scale;
            frames(frame, body, 2);
            check_widths(490.0f, 106.0f, 64.0f);

            // A double click on each edge gives its column the full width back in a wide table.
            for (usize index = 0; index < 2; ++index) {
                const math::vec2 at = all_grips(frame)[index].bounds.centre();
                click(frame, at, body);
                click(frame, at, body);
                frames(frame, body, 2);
                wait(frame, body);
            }
            check_widths(370.0f, 180.0f, 110.0f);
            width = 400.0f * scale;
            frames(frame, body, 2);

            // Both edges dragged left: Name has nothing left to give, so they stay, and nothing wider is remembered.
            for (const f32 edge : rest) {
                drag_by(frame, math::vec2(edge, y), math::vec2(-50.0f * scale, 0.0f), body);
                check_grips(centres_of(all_grips(frame)), rest, 1.0f);
                wait(frame, body);
            }
            check_widths(160.0f, 136.0f, 64.0f);
            width = 700.0f * scale;
            frames(frame, body, 2);
            check_widths(460.0f, 136.0f, 64.0f);
        }
    }

    TEST_CASE("table_view - at 150 %, a drag stops where the FILL column comes to its scaled least") {
        // #327, review C1R2-3: the drag limit at 150 %, where the FILL column's least is TABLE_MIN_COLUMN scaled.
        constexpr f32 scale = 1.5f;
        kit_test::kit_test_frame frame(WIDE_DISPLAY);
        frame.kit().apply_theme(kit_test::builtin("Midnight"), scale);
        table_fixture table;
        table.props.size = math::vec2(600.0f * scale, 300.0f);
        const std::function<void()> body = [&] {
            table.draw();
        };
        const f32 least = view_px(TABLE_MIN_COLUMN, frame.kit().tokens());
        REQUIRE(least == doctest::Approx(36.0f));
        frames(frame, body, 2);
        const std::vector<rect> rest = header_cells(frame);
        const f32 room = rest[2].width() - least;
        REQUIRE(room > 10.0f);
        REQUIRE(all_grips(frame).size() == 2);
        // Changed by's leading grip dragged past the room: it stops there, Edit keeps its least.
        const math::vec2 from = all_grips(frame)[1].bounds.centre();
        drag_by(frame, from, math::vec2(-(room + 40.0f), 0.0f), body);
        std::vector<rect> now = header_cells(frame);
        CHECK(std::abs(now[3].width() - (150.0f * scale + room)) <= 1.0f);
        CHECK(std::abs(now[2].width() - least) <= 1.0f);
        CHECK(now[4] == rest[4]);
        CHECK(std::abs(all_grips(frame)[1].bounds.centre().x - (from.x - room)) <= 1.0f);
        // Back 30 px right, then Entity's grip dragged 100 px right: Entity takes the 30 and stops.
        wait(frame, body);
        drag_by(frame, all_grips(frame)[1].bounds.centre(), math::vec2(30.0f, 0.0f), body);
        wait(frame, body);
        const math::vec2 entity = all_grips(frame)[0].bounds.centre();
        drag_by(frame, entity, math::vec2(100.0f, 0.0f), body);
        now = header_cells(frame);
        CHECK(std::abs(now[0].width() - (150.0f * scale + 30.0f)) <= 1.0f);
        CHECK(std::abs(now[2].width() - least) <= 1.0f);
        CHECK(now[4] == rest[4]);
    }

    TEST_CASE("table_view - a resizable column's divider is one line2 line at rest, hovered and dragged") {
        kit_test::kit_test_frame frame(TABLE_DISPLAY);
        table_fixture table;
        table.props.size = math::vec2(946.0f, 300.0f);
        const std::function<void()> body = [&] {
            table.draw();
        };
        frames(frame, body, 2);
        const ImGuiWindow *kitWindow = ImGui::FindWindowByName("Kit");
        REQUIRE(kitWindow != nullptr);
        const theme_colour line2 = colour_of(frame, colour_token::LINE2);
        const theme_colour faint = colour_of(frame, colour_token::FAINT);
        const theme_colour accent = colour_of(frame, colour_token::ACCENT);
        // The owner's ruling on form 17c: at rest a 1 px line2 rule down the middle of each grip, so it can be found.
        // His round 4 look changed this test's header-only rule to one line from the header's top through every row,
        // drawn in the rows' window over their fills ("It must be one single line as it moves everything together").
        // His round 5 look changed its faint under the pointer and accent while dragged to line2 throughout: "Keep the
        // line using the dark accent colour, I don't like the changing hovered or clicked."
        const ImDrawList &rows = *view_window(frame, "pins")->DrawList;
        const f32 bottom = items_of(frame, widget_kind::TABLE_ROW).back().bounds.max.y;
        const auto runs = [&rows](const theme_colour &colour, const rect &grip) {
            return editor_test::drawn_runs(rows, colour, grip.min.x, grip.max.x);
        };
        std::vector<record_item> grips = all_grips(frame);
        REQUIRE(grips.size() == 2);
        for (const record_item &grip : grips) {
            CHECK(grip.line == colour_token::LINE2);
            const std::vector<rect> rule = runs(line2, grip.bounds);
            REQUIRE(rule.size() == 1);
            CHECK(rule.front().width() == 1.0f);
            CHECK(rule.front().min.y == grip.bounds.min.y);
            CHECK(rule.front().max.y == bottom);
            CHECK(runs(accent, grip.bounds).empty());
            CHECK(editor_test::drawn_runs(*kitWindow->DrawList, line2, grip.bounds.min.x, grip.bounds.max.x).empty());
        }
        // Under the pointer and while dragged the line stays line2; the resize pointer shows it can be dragged.
        const math::vec2 from = grips[0].bounds.centre();
        frame.set_mouse(from, false);
        frames(frame, body, 2);
        CHECK(ImGui::GetMouseCursor() == ImGuiMouseCursor_ResizeEW);
        grips = all_grips(frame);
        CHECK(grips[0].has(item_state_flags::HOVERED));
        CHECK(grips[0].line == colour_token::LINE2);
        CHECK(grips[1].line == colour_token::LINE2);
        std::vector<rect> lit = runs(line2, grips[0].bounds);
        REQUIRE(lit.size() == 1);
        CHECK(lit.front().width() == 1.0f);
        CHECK(lit.front().max.y == bottom);
        CHECK(runs(faint, grips[0].bounds).empty());
        CHECK(runs(accent, grips[0].bounds).empty());
        frame.set_mouse(from, true);
        frames(frame, body);
        frame.set_mouse(from + math::vec2(20.0f, 0.0f), true);
        frames(frame, body, 2);
        grips = all_grips(frame);
        CHECK(grips[0].has(item_state_flags::HELD));
        CHECK(grips[0].line == colour_token::LINE2);
        CHECK(ImGui::GetMouseCursor() == ImGuiMouseCursor_ResizeEW);
        lit = editor_test::drawn_runs(*view_window(frame, "pins")->DrawList, line2, grips[0].bounds.min.x,
          grips[0].bounds.max.x);
        REQUIRE(lit.size() == 1);
        CHECK(lit.front().width() == 1.0f);
        CHECK(editor_test::drawn_runs(*view_window(frame, "pins")->DrawList, accent, grips[0].bounds.min.x,
          grips[0].bounds.max.x).empty());
        frame.set_mouse(from + math::vec2(20.0f, 0.0f), false);
        frames(frame, body, 2);
    }

    TEST_CASE("list_view - a resizable log list's column edges show a rule and drag the time, level and category") {
        kit_test::kit_test_frame frame;
        // A code font's advance, so the time column has its 12 cells (82.8 px).
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        list_fixture list;
        list.props.look = list_look::LOG;
        list.props.size = math::vec2(653.0f, 200.0f);
        list.props.resizable = true;
        list.lines = {
            log_line{"12:02:41.118", "engine", "startup scene 'grid_sweeper.scene.json'", core::log_level::INFO},
            log_line{"12:03:14.508", "audio", "clip 'audio/flag.ogg' not imported yet", core::log_level::WARN},
            log_line{"12:03:15.000", "editor", "persist failed", core::log_level::ERR},
            log_line{"12:03:16.000", "jobs", "worker 3 idle", core::log_level::DEBUG},
        };
        const std::function<void()> body = [&] {
            list.draw();
        };
        frames(frame, body, 2);
        const std::vector<record_item> rows = items_of(frame, widget_kind::LOG_ROW);
        REQUIRE(rows.size() == 4);
        const token_set &tokens = frame.kit().tokens();
        const log_line_columns own = arrange_log_line(rows[0].bounds, true, frame.kit().metrics(), tokens);
        const f32 gap = tokens.px(metric::GAP_LOG);
        // A grip in the gap after the time, level and category, down the lines shown (not the empty view below them).
        std::vector<record_item> grips = log_grips(frame);
        REQUIRE(grips.size() == 3);
        CHECK(grips[0].bounds == rect{math::vec2(own.time.max.x, 0.0f), math::vec2(own.time.max.x + gap, 76.0f)});
        CHECK(grips[1].bounds.min.x == own.level.max.x);
        CHECK(grips[2].bounds.min.x == own.category.max.x);
        // The owner's ruling on form 17c: at rest each shows a 1 px line2 rule through the lines, so it can be found.
        const theme_colour line2 = colour_of(frame, colour_token::LINE2);
        for (const record_item &grip : grips) {
            CHECK(grip.line == colour_token::LINE2);
            const std::optional<rect> rule = bounds_in(*view_window(frame, "log")->DrawList, line2, grip.bounds);
            REQUIRE(rule.has_value());
            CHECK(rule->width() == 1.0f);
            CHECK(rule->height() == 76.0f);
        }
        // Under the pointer: the resize arrows and the rule still line2, the row's tooltip held off (the owner's
        // round 4 look made this test's accent faint, his round 5 look line2: "Keep the line using the dark accent
        // colour, I don't like the changing hovered or clicked.").
        const math::vec2 from = grips[1].bounds.centre();
        frame.set_mouse(from, false);
        frames(frame, body, 2);
        CHECK(ImGui::GetMouseCursor() == ImGuiMouseCursor_ResizeEW);
        CHECK(log_grips(frame)[1].has(item_state_flags::HOVERED));
        CHECK(log_grips(frame)[1].line == colour_token::LINE2);
        const std::optional<rect> lit = bounds_in(*view_window(frame, "log")->DrawList, line2, grips[1].bounds);
        REQUIRE(lit.has_value());
        CHECK(lit->width() == 1.0f);
        CHECK_FALSE(bounds_in(*view_window(frame, "log")->DrawList, colour_of(frame, colour_token::FAINT),
          grips[1].bounds).has_value());
        // Dragging the level's edge 30 px right widens the level; the category keeps its width after it.
        drag_by(frame, from, math::vec2(30.0f, 0.0f), body);
        grips = log_grips(frame);
        CHECK(grips[0].bounds.min.x == own.time.max.x);
        CHECK(grips[1].bounds.min.x == own.level.max.x + 30.0f);
        CHECK(grips[2].bounds.min.x == own.category.max.x + 30.0f);
        // Never narrower than TABLE_MIN_COLUMN.
        wait(frame, body);
        drag_by(frame, grips[1].bounds.centre(), math::vec2(-200.0f, 0.0f), body);
        grips = log_grips(frame);
        CHECK(grips[1].bounds.min.x == own.level.min.x + TABLE_MIN_COLUMN);
        // The time column drags too (to whole pixels: its own width is a fraction, 12 cells of the code font).
        wait(frame, body);
        drag_by(frame, grips[0].bounds.centre(), math::vec2(-20.0f, 0.0f), body);
        grips = log_grips(frame);
        const f32 shift = grips[0].bounds.min.x - own.time.max.x;
        CHECK(std::abs(shift + 20.0f) <= 0.5f);
        // A double click on a grip gives its column its own width back.
        wait(frame, body);
        const math::vec2 level = grips[1].bounds.centre();
        click(frame, level, body);
        click(frame, level, body);
        frames(frame, body, 2);
        grips = log_grips(frame);
        CHECK(grips[1].bounds.min.x == own.level.max.x + shift);
        CHECK(grips[0].bounds.min.x == own.time.max.x + shift);
        // Without the time column: the level's and category's grips only.
        list.props.showTime = false;
        frames(frame, body, 2);
        CHECK(log_grips(frame).size() == 2);
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("list_view - a log column's drag stops where the message comes to TABLE_MIN_COLUMN, its grip in view") {
        // #327, narrow panels: a drag widens the time, level or category only by what the message has over
        // TABLE_MIN_COLUMN, so the message keeps its least and the grips stay inside the view, where they are found.
        kit_test::kit_test_frame frame;
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        list_fixture list;
        list.props.look = list_look::LOG;
        list.props.size = math::vec2(400.0f, 200.0f);
        list.props.resizable = true;
        list.lines = {
            log_line{"12:02:41.118", "engine", "startup scene 'grid_sweeper.scene.json'", core::log_level::INFO},
            log_line{"12:03:14.508", "audio", "clip 'audio/flag.ogg' not imported yet", core::log_level::WARN},
        };
        const std::function<void()> body = [&] {
            list.draw();
        };
        frames(frame, body, 2);
        const std::vector<record_item> rows = items_of(frame, widget_kind::LOG_ROW);
        REQUIRE(rows.size() == 2);
        const token_set &tokens = frame.kit().tokens();
        const log_line_columns own = arrange_log_line(rows[0].bounds, true, frame.kit().metrics(), tokens);
        const f32 room = own.message.width() - TABLE_MIN_COLUMN;
        REQUIRE(room > 0.0f);
        const f32 end = rows[0].bounds.max.x - tokens.px(metric::PAD_CONTROL);
        // The message after the category's grip: what is left of the row from the grip to the padding.
        const auto message = [&] {
            return end - log_grips(frame)[2].bounds.max.x;
        };
        CHECK(message() == doctest::Approx(own.message.width()));

        // The category's edge dragged 60 px past the message's room: it follows the pointer only by the room, then
        // stops; the message keeps TABLE_MIN_COLUMN (to the whole pixel the width is kept in).
        std::vector<record_item> grips = log_grips(frame);
        REQUIRE(grips.size() == 3);
        const math::vec2 from = grips[2].bounds.centre();
        drag_by(frame, from, math::vec2(room + 60.0f, 0.0f), body);
        grips = log_grips(frame);
        CHECK(std::abs(grips[2].bounds.min.x - (own.category.max.x + room)) <= 0.5f);
        CHECK(std::abs(message() - TABLE_MIN_COLUMN) <= 0.5f);
        CHECK(grips[2].bounds.max.x <= end);
        // With the message at its least, the time's edge dragged right stays (but for the whole pixel its fractional
        // width is kept to): no column widens past the message's least.
        wait(frame, body);
        const math::vec2 time = grips[0].bounds.centre();
        drag_by(frame, time, math::vec2(50.0f, 0.0f), body);
        grips = log_grips(frame);
        CHECK(std::abs(grips[0].bounds.centre().x - time.x) <= 1.0f);
        CHECK(message() >= TABLE_MIN_COLUMN - 1.0f);
        // Narrowing is not bounded by the room: the category's edge back 40 px follows the pointer.
        wait(frame, body);
        const math::vec2 back = grips[2].bounds.centre();
        drag_by(frame, back, math::vec2(-40.0f, 0.0f), body);
        CHECK(log_grips(frame)[2].bounds.centre().x == doctest::Approx(back.x - 40.0f));
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("list_view - narrowed after a drag, the message keeps TABLE_MIN_COLUMN and the grips stay in view") {
        // #327, review S3: the category widened to its most in a wide log, then the log narrowed (the Console's dock
        // made smaller). The message keeps its least, the category's grip stays in the view, where it is dragged
        // again, and the width dragged to comes back as the log widens.
        kit_test::kit_test_frame frame;
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        list_fixture list;
        list.props.look = list_look::LOG;
        list.props.size = math::vec2(400.0f, 200.0f);
        list.props.resizable = true;
        list.lines = {
            log_line{"12:02:41.118", "engine", "startup scene 'grid_sweeper.scene.json'", core::log_level::INFO},
            log_line{"12:03:14.508", "audio", "clip 'audio/flag.ogg' not imported yet", core::log_level::WARN},
        };
        const std::function<void()> body = [&] {
            list.draw();
        };
        frames(frame, body, 2);
        const token_set &tokens = frame.kit().tokens();
        const auto first_row = [&] {
            const std::vector<record_item> rows = items_of(frame, widget_kind::LOG_ROW);
            REQUIRE(rows.size() == 2);
            return rows[0].bounds;
        };
        const log_line_columns wide = arrange_log_line(first_row(), true, frame.kit().metrics(), tokens);
        const f32 room = wide.message.width() - TABLE_MIN_COLUMN;
        REQUIRE(room > 60.0f);
        // The message after the category's grip: what is left of the row from the grip to the padding.
        const auto message = [&] {
            return first_row().max.x - tokens.px(metric::PAD_CONTROL) - log_grips(frame)[2].bounds.max.x;
        };
        drag_by(frame, log_grips(frame)[2].bounds.centre(), math::vec2(room + 60.0f, 0.0f), body);
        REQUIRE(std::abs(message() - TABLE_MIN_COLUMN) <= 0.5f);
        const f32 dragged = log_grips(frame)[2].bounds.min.x;

        // Narrowed by 50: the category gives the 50 back, the message keeps its least, every grip in the row.
        const auto narrowed = [&] {
            CHECK(std::abs(message() - TABLE_MIN_COLUMN) <= 0.5f);
            CHECK(std::abs(log_grips(frame)[2].bounds.min.x - (dragged - 50.0f)) <= 0.5f);
            for (const record_item &grip : log_grips(frame)) {
                CHECK(grip.bounds.max.x <= first_row().max.x);
            }
        };
        list.props.size = math::vec2(350.0f, 200.0f);
        wait(frame, body);
        narrowed();
        // Widened again, the width dragged to is back.
        list.props.size = math::vec2(400.0f, 200.0f);
        frames(frame, body, 2);
        CHECK(std::abs(log_grips(frame)[2].bounds.min.x - dragged) <= 0.5f);
        // Narrowed again, the category's grip drags from where it is shown: 20 px left, it follows the pointer.
        list.props.size = math::vec2(350.0f, 200.0f);
        frames(frame, body, 2);
        narrowed();
        const math::vec2 from = log_grips(frame)[2].bounds.centre();
        drag_by(frame, from, math::vec2(-20.0f, 0.0f), body);
        CHECK(std::abs(log_grips(frame)[2].bounds.centre().x - (from.x - 20.0f)) <= 0.5f);
        CHECK(std::abs(message() - (TABLE_MIN_COLUMN + 20.0f)) <= 0.5f);
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("list_view - narrowed after two drags, a press moves no grip and a drag follows the pointer") {
        // #327, review C1R2-1 and C1R2-3: the level and category dragged wider, then the log narrowed, so both give
        // width back to keep the message at its least. A press on any grip moves none of them; a drag of the
        // category's or the level's moves its grip with the pointer while held, the grips before it staying, at 100
        // and 150 %.
        for (const f32 scale : SCALES) {
            CAPTURE(scale);
            const fixed_text_metrics metrics;
            kit_test::kit_test_frame frame(WIDE_DISPLAY);
            frame.kit().apply_theme(kit_test::builtin("Midnight"), scale);
            frame.kit().set_metrics(&metrics);
            list_fixture list = resizable_log(653.0f * scale);
            const std::function<void()> body = [&] {
                list.draw();
            };
            const f32 least = view_px(TABLE_MIN_COLUMN, frame.kit().tokens());
            frames(frame, body, 2);
            REQUIRE(log_grips(frame).size() == 3);
            drag_by(frame, log_grips(frame)[1].bounds.centre(), math::vec2(100.0f * scale, 0.0f), body);
            wait(frame, body);
            drag_by(frame, log_grips(frame)[2].bounds.centre(), math::vec2(100.0f * scale, 0.0f), body);
            wait(frame, body);
            const std::vector<f32> wide = centres_of(log_grips(frame));

            // Narrowed by 300 px: the level and category each give back part of what they were widened by.
            list.props.size = math::vec2(353.0f * scale, 200.0f);
            frames(frame, body, 2);
            REQUIRE(std::abs(log_message_width(frame) - least) <= 0.5f);
            const std::vector<f32> rest = centres_of(log_grips(frame));
            REQUIRE(rest[1] < wide[1] - 10.0f * scale);
            REQUIRE(rest[2] - rest[1] < wide[2] - wide[1] - 10.0f * scale);
            const f32 y = log_grips(frame)[0].bounds.centre().y;

            // A press on each grip, held and let go without moving: no grip moves.
            for (usize index = 0; index < rest.size(); ++index) {
                CAPTURE(index);
                const math::vec2 at(rest[index], y);
                hold_at(frame, at, body);
                check_grips(centres_of(log_grips(frame)), rest, 0.5f);
                let_go(frame, at, body);
                check_grips(centres_of(log_grips(frame)), rest, 0.5f);
                wait(frame, body);
            }

            // The category's grip dragged left: it follows the pointer while held, the time's and level's stay, and
            // the message takes what the category gives.
            const math::vec2 category(rest[2], y);
            hold_at(frame, category, body);
            move_held(frame, category - math::vec2(20.0f * scale, 0.0f), body);
            check_grips(centres_of(log_grips(frame)), {rest[0], rest[1], rest[2] - 20.0f * scale}, 1.0f);
            move_held(frame, category - math::vec2(40.0f * scale, 0.0f), body);
            check_grips(centres_of(log_grips(frame)), {rest[0], rest[1], rest[2] - 40.0f * scale}, 1.0f);
            let_go(frame, category - math::vec2(40.0f * scale, 0.0f), body);
            check_grips(centres_of(log_grips(frame)), {rest[0], rest[1], rest[2] - 40.0f * scale}, 1.0f);
            CHECK(std::abs(log_message_width(frame) - (least + 40.0f * scale)) <= 1.0f);

            // The level's grip dragged left: it follows, the category's grip moves with it.
            wait(frame, body);
            drag_by(frame, math::vec2(rest[1], y), math::vec2(-20.0f * scale, 0.0f), body);
            check_grips(
              centres_of(log_grips(frame)),
              {rest[0], rest[1] - 20.0f * scale, rest[2] - 60.0f * scale},
              1.0f
            );
            frame.kit().set_metrics(nullptr);
        }
    }

    TEST_CASE("list_view - narrowed after one drag, the next grip follows the pointer, the dragged one stays") {
        // #327, review C1R2-1: only the level dragged wider, then the log narrowed, so the level gives width back.
        // The category's grip, between the category and the message, follows the pointer; the level's stays.
        for (const f32 scale : SCALES) {
            CAPTURE(scale);
            const fixed_text_metrics metrics;
            kit_test::kit_test_frame frame(WIDE_DISPLAY);
            frame.kit().apply_theme(kit_test::builtin("Midnight"), scale);
            frame.kit().set_metrics(&metrics);
            list_fixture list = resizable_log(653.0f * scale);
            const std::function<void()> body = [&] {
                list.draw();
            };
            const f32 least = view_px(TABLE_MIN_COLUMN, frame.kit().tokens());
            frames(frame, body, 2);
            REQUIRE(log_grips(frame).size() == 3);
            drag_by(frame, log_grips(frame)[1].bounds.centre(), math::vec2(200.0f * scale, 0.0f), body);
            wait(frame, body);
            const std::vector<f32> wide = centres_of(log_grips(frame));
            list.props.size = math::vec2(353.0f * scale, 200.0f);
            frames(frame, body, 2);
            REQUIRE(std::abs(log_message_width(frame) - least) <= 0.5f);
            const std::vector<f32> rest = centres_of(log_grips(frame));
            REQUIRE(rest[1] < wide[1] - 10.0f * scale);
            const f32 y = log_grips(frame)[0].bounds.centre().y;

            const math::vec2 category(rest[2], y);
            hold_at(frame, category, body);
            check_grips(centres_of(log_grips(frame)), rest, 0.5f);
            move_held(frame, category - math::vec2(15.0f * scale, 0.0f), body);
            check_grips(centres_of(log_grips(frame)), {rest[0], rest[1], rest[2] - 15.0f * scale}, 1.0f);
            move_held(frame, category - math::vec2(30.0f * scale, 0.0f), body);
            check_grips(centres_of(log_grips(frame)), {rest[0], rest[1], rest[2] - 30.0f * scale}, 1.0f);
            let_go(frame, category - math::vec2(30.0f * scale, 0.0f), body);
            check_grips(centres_of(log_grips(frame)), {rest[0], rest[1], rest[2] - 30.0f * scale}, 1.0f);
            CHECK(std::abs(log_message_width(frame) - (least + 30.0f * scale)) <= 1.0f);
            frame.kit().set_metrics(nullptr);
        }
    }

    TEST_CASE("list_view - narrowed after a drag, a click on a grip keeps the width dragged to for a wider log") {
        // #327, review C1R2-2: a click without movement writes nothing, so the width the user dragged to comes back
        // as the log widens again.
        for (const f32 scale : SCALES) {
            CAPTURE(scale);
            const fixed_text_metrics metrics;
            kit_test::kit_test_frame frame(WIDE_DISPLAY);
            frame.kit().apply_theme(kit_test::builtin("Midnight"), scale);
            frame.kit().set_metrics(&metrics);
            list_fixture list = resizable_log(653.0f * scale);
            const std::function<void()> body = [&] {
                list.draw();
            };
            frames(frame, body, 2);
            REQUIRE(log_grips(frame).size() == 3);
            drag_by(frame, log_grips(frame)[1].bounds.centre(), math::vec2(200.0f * scale, 0.0f), body);
            wait(frame, body);
            const std::vector<f32> wide = centres_of(log_grips(frame));
            list.props.size = math::vec2(353.0f * scale, 200.0f);
            frames(frame, body, 2);
            const std::vector<f32> rest = centres_of(log_grips(frame));
            REQUIRE(rest[1] < wide[1] - 10.0f * scale);
            click(frame, math::vec2(rest[1], log_grips(frame)[1].bounds.centre().y), body);
            frames(frame, body, 2);
            check_grips(centres_of(log_grips(frame)), rest, 0.5f);
            wait(frame, body);
            list.props.size = math::vec2(653.0f * scale, 200.0f);
            frames(frame, body, 2);
            check_grips(centres_of(log_grips(frame)), wide, 0.5f);
            frame.kit().set_metrics(nullptr);
        }
    }

    TEST_CASE("list_view - narrowed after two drags, a double click on a grip gives that column its own width back") {
        // #327, review C1R2-1: the double click still resets in a narrowed log, the other dragged column keeping the
        // width it was dragged to for when the log widens.
        for (const f32 scale : SCALES) {
            CAPTURE(scale);
            const fixed_text_metrics metrics;
            kit_test::kit_test_frame frame(WIDE_DISPLAY);
            frame.kit().apply_theme(kit_test::builtin("Midnight"), scale);
            frame.kit().set_metrics(&metrics);
            list_fixture list = resizable_log(653.0f * scale);
            const std::function<void()> body = [&] {
                list.draw();
            };
            frames(frame, body, 2);
            REQUIRE(log_grips(frame).size() == 3);
            const std::vector<record_item> rows = items_of(frame, widget_kind::LOG_ROW);
            REQUIRE_FALSE(rows.empty());
            const log_line_columns own = arrange_log_line(rows[0].bounds, true, metrics, frame.kit().tokens());
            drag_by(frame, log_grips(frame)[1].bounds.centre(), math::vec2(100.0f * scale, 0.0f), body);
            wait(frame, body);
            drag_by(frame, log_grips(frame)[2].bounds.centre(), math::vec2(100.0f * scale, 0.0f), body);
            wait(frame, body);
            std::vector<record_item> grips = log_grips(frame);
            const f32 category = grips[2].bounds.min.x - grips[1].bounds.max.x;
            list.props.size = math::vec2(353.0f * scale, 200.0f);
            frames(frame, body, 2);
            REQUIRE(log_grips(frame)[1].bounds.min.x < own.level.max.x + 90.0f * scale);
            const math::vec2 level = log_grips(frame)[1].bounds.centre();
            click(frame, level, body);
            click(frame, level, body);
            frames(frame, body, 2);
            CHECK(std::abs(log_grips(frame)[1].bounds.min.x - own.level.max.x) <= 0.5f);
            wait(frame, body);
            list.props.size = math::vec2(653.0f * scale, 200.0f);
            frames(frame, body, 2);
            grips = log_grips(frame);
            CHECK(std::abs(grips[1].bounds.min.x - own.level.max.x) <= 0.5f);
            CHECK(std::abs(grips[2].bounds.min.x - grips[1].bounds.max.x - category) <= 0.5f);
            frame.kit().set_metrics(nullptr);
        }
    }

    TEST_CASE("list_view - at 150 %, a log column's drag stops where the message comes to its scaled least") {
        // #327, review C1R2-3: the drag limit at 150 %, where the message's least is TABLE_MIN_COLUMN scaled.
        constexpr f32 scale = 1.5f;
        const fixed_text_metrics metrics;
        kit_test::kit_test_frame frame(WIDE_DISPLAY);
        frame.kit().apply_theme(kit_test::builtin("Midnight"), scale);
        frame.kit().set_metrics(&metrics);
        list_fixture list = resizable_log(400.0f * scale);
        const std::function<void()> body = [&] {
            list.draw();
        };
        const f32 least = view_px(TABLE_MIN_COLUMN, frame.kit().tokens());
        REQUIRE(least == doctest::Approx(36.0f));
        frames(frame, body, 2);
        const f32 room = log_message_width(frame) - least;
        REQUIRE(room > 10.0f);
        const math::vec2 from = log_grips(frame)[2].bounds.centre();
        drag_by(frame, from, math::vec2(room + 60.0f, 0.0f), body);
        CHECK(std::abs(log_grips(frame)[2].bounds.centre().x - (from.x + room)) <= 1.0f);
        CHECK(std::abs(log_message_width(frame) - least) <= 1.0f);
        // Narrowing is not bounded by the room: back 40 px, the grip follows.
        wait(frame, body);
        const math::vec2 back = log_grips(frame)[2].bounds.centre();
        drag_by(frame, back, math::vec2(-40.0f, 0.0f), body);
        CHECK(std::abs(log_grips(frame)[2].bounds.centre().x - (back.x - 40.0f)) <= 1.0f);
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("list_view - a persist scope seeds a log column's width from the width store, which hears of it once "
              "at the release and at a reset (#352)") {
        kit_test::kit_test_frame frame;
        std::vector<std::pair<std::string, std::optional<f32>>> told = {};
        frame.kit().set_widths({
          .find = [](std::string_view key) {
              return key == "log:console/level" ? std::optional<f32>(90.0f) : std::nullopt;
          },
          .remember = [&told](std::string_view key, std::optional<f32> width) {
              CHECK((!width.has_value() || !ImGui::IsMouseDown(ImGuiMouseButton_Left)));  // never during a drag
              told.emplace_back(key, width);
          },
        });
        list_fixture list = resizable_log(653.0f);
        list.props.persistScope = "log:console";
        const std::function<void()> body = [&] {
            list.draw();
        };
        frames(frame, body, 2);
        REQUIRE(log_grips(frame).size() == 3);
        CHECK(log_grips(frame)[1].bounds.min.x - log_grips(frame)[0].bounds.max.x == doctest::Approx(90.0f));
        const math::vec2 from = log_grips(frame)[1].bounds.centre();
        drag_by(frame, from, math::vec2(20.0f, 0.0f), body);
        REQUIRE(told.size() == 1);
        CHECK(told[0].first == "log:console/level");
        CHECK(told[0].second.value_or(0.0f) == doctest::Approx(110.0f));
        wait(frame, body);
        const math::vec2 back = log_grips(frame)[1].bounds.centre();
        click(frame, back, body);
        click(frame, back, body);
        frames(frame, body, 2);
        REQUIRE(told.size() == 2);
        CHECK(told[1] == std::pair<std::string, std::optional<f32>>("log:console/level", std::nullopt));
    }

    TEST_CASE("list_view - a log list that is not resizable has no grips and no rules between its columns") {
        kit_test::kit_test_frame frame;
        list_fixture list;
        list.props.look = list_look::LOG;
        list.props.size = math::vec2(653.0f, 200.0f);
        list.lines = {log_line{"12:02:41.118", "engine", "startup", core::log_level::INFO}};
        const std::function<void()> body = [&] {
            list.draw();
        };
        frames(frame, body, 2);
        CHECK(log_grips(frame).empty());
        const std::vector<record_item> rows = items_of(frame, widget_kind::LOG_ROW);
        REQUIRE(rows.size() == 1);
        const kit_context &context = frame.kit();
        const log_line_columns own = arrange_log_line(rows[0].bounds, true, context.metrics(), context.tokens());
        const rect gap{math::vec2(own.time.max.x, 0.0f), math::vec2(own.level.min.x, rows[0].bounds.max.y)};
        CHECK(vertices_in(*view_window(frame, "log")->DrawList, colour_of(frame, colour_token::LINE2), gap) == 0);
    }

    TEST_CASE("arrange_log_line - dragged widths replace the time, level and category, never under the least") {
        const fixed_text_metrics metrics;
        const token_set tokens = make_token_set(kit_test::builtin("Midnight"));
        const rect area = rect::at(math::vec2(0.0f, 0.0f), math::vec2(653.0f, 19.0f));
        const log_line_columns own = arrange_log_line(area, true, metrics, tokens);
        const std::array<f32, LOG_RESIZABLE_COLUMNS> widths = {100.0f, 0.0f, 3.0f};
        const log_line_columns dragged = arrange_log_line(area, true, metrics, tokens, widths);
        CHECK(dragged.time.width() == 100.0f);
        CHECK(dragged.level.width() == own.level.width());
        CHECK(dragged.category.width() == TABLE_MIN_COLUMN);
        CHECK(dragged.message.max.x == own.message.max.x);
        // Without the time column its width is not read.
        CHECK(arrange_log_line(area, false, metrics, tokens, widths).level.width() == own.level.width());
        const std::array<f32, 1> nan = {std::numeric_limits<f32>::quiet_NaN()};
        CHECK(arrange_log_line(area, true, metrics, tokens, nan) == own);
    }

    TEST_CASE("table_row - a selectable row presses, a widget in its cell takes its own click, the layout goes on") {
        kit_test::kit_test_frame frame(TABLE_DISPLAY);
        table_fixture table;
        table.props.size = math::vec2(946.0f, 300.0f);
        table.props.selectable = true;
        table.selected = 1;
        bool below = false;
        const std::function<void()> body = [&] {
            table.draw();
            below = layout_cursor().y >= 300.0f;
        };
        frames(frame, body, 2);
        CHECK(below);
        std::vector<record_item> rows = items_of(frame, widget_kind::TABLE_ROW);
        REQUIRE(rows.size() == 4);
        CHECK(rows[1].fill == colour_token::ACCENT_SOFT);
        CHECK(rows[1].text == colour_token::ACCENT_TEXT);
        click(frame, rows[2].bounds.centre(), body);
        wait(frame, body);
        REQUIRE(table.pressed.has_value());
        CHECK(*table.pressed == 2);
        // The unpin button in the last cell: its own press, not the row's.
        table.pressed.reset();
        const std::vector<record_item> buttons = items_of(frame, widget_kind::ICON_BUTTON);
        REQUIRE(buttons.size() == 4);
        CHECK(buttons[3].bounds.min.x == doctest::Approx(910.0f));
        click(frame, buttons[3].bounds.centre(), body);
        wait(frame, body);
        REQUIRE(table.unpinned.has_value());
        CHECK(*table.unpinned == 3);
        CHECK_FALSE(table.pressed.has_value());
        // Each row stays 30 tall whatever its cells submitted.
        rows = items_of(frame, widget_kind::TABLE_ROW);
        CHECK(rows[3].bounds.min.y == 24.0f + 90.0f);
        // Not selectable: rows take no hover and no press.
        table.props.selectable = false;
        frame.set_mouse(rows[0].bounds.centre(), false);
        frames(frame, body, 2);
        CHECK(items_of(frame, widget_kind::TABLE_ROW)[0].fill == colour_token::CLEAR);
        click(frame, rows[0].bounds.centre(), body);
        CHECK_FALSE(table.pressed.has_value());
    }

    TEST_CASE("table_row - a double click or Enter activates a selectable row, never one click, Space or a plain row") {
        kit_test::kit_test_frame frame(TABLE_DISPLAY);
        table_fixture table;
        table.props.size = math::vec2(946.0f, 300.0f);
        table.props.selectable = true;
        const std::function<void()> body = [&] {
            table.draw();
        };
        frames(frame, body, 2);
        const std::vector<record_item> rows = items_of(frame, widget_kind::TABLE_ROW);
        REQUIRE(rows.size() == 4);
        // One click presses and selects, and activates nothing.
        click(frame, rows[2].bounds.centre(), body);
        CHECK(table.pressed == std::optional<usize>(2));
        CHECK(table.activates.empty());
        // A second click inside ImGui's double-click time activates the row under it, once.
        click(frame, rows[2].bounds.centre(), body);
        CHECK(table.activates == std::vector<usize>{2});
        wait(frame, body);
        table.activates.clear();
        // Enter on the row a click gave the keyboard to (ImGui's cursor hidden, so ImGui activates nothing itself).
        click(frame, rows[1].bounds.centre(), body);
        wait(frame, body);
        REQUIRE(table.activates.empty());
        press(frame, ImGuiKey_Enter, body);
        CHECK(table.activates == std::vector<usize>{1});
        press(frame, ImGuiKey_KeypadEnter, body);
        CHECK(table.activates == std::vector<usize>{1, 1});
        // With ImGui's keyboard cursor showing: Down moves it to the next row, Enter activates that one through ImGui's
        // own activation (which presses the row too), and Space presses without activating.
        enable_keyboard();
        table.activates.clear();
        table.pressed.reset();
        press(frame, ImGuiKey_DownArrow, body);
        REQUIRE(ImGui::GetCurrentContext()->NavId == items_of(frame, widget_kind::TABLE_ROW)[2].id);
        press(frame, ImGuiKey_Enter, body);
        CHECK(table.activates == std::vector<usize>{2});
        CHECK(table.pressed == std::optional<usize>(2));
        table.pressed.reset();
        press(frame, ImGuiKey_Space, body);
        CHECK(table.pressed == std::optional<usize>(2));
        CHECK(table.activates == std::vector<usize>{2});
        ImGui::GetIO().ConfigFlags &= ~ImGuiConfigFlags_NavEnableKeyboard;
        table.activates.clear();
        // A disabled table activates nothing, by the pointer or by Enter.
        table.disabled = true;
        frames(frame, body, 2);
        click(frame, rows[3].bounds.centre(), body);
        click(frame, rows[3].bounds.centre(), body);
        press(frame, ImGuiKey_Enter, body);
        CHECK(table.activates.empty());
        table.disabled = false;
        wait(frame, body);
        // Nor does a table whose rows are not selectable.
        table.props.selectable = false;
        frames(frame, body, 2);
        click(frame, rows[0].bounds.centre(), body);
        click(frame, rows[0].bounds.centre(), body);
        press(frame, ImGuiKey_Enter, body);
        CHECK(table.activates.empty());
    }

    TEST_CASE("table_view - #418 a window that appears with a table as its first item reaches no row") {
        kit_test::kit_test_frame frame(TABLE_DISPLAY);
        enable_keyboard();
        constexpr std::array<table_column, 1> COLUMNS = {{{.header = "Name"}}};
        std::vector<usize> reached = {};
        bool shown = false;
        const std::function<void()> body = [&] {
            (void) button("other", {.label = "Other"}, rect::at(math::vec2(600.0f, 20.0f), math::vec2(80.0f, 24.0f)));
            if (!shown) {
                return;
            }
            ImGui::SetNextWindowPos(ImVec2(0.0f, 60.0f));
            ImGui::SetNextWindowSize(ImVec2(400.0f, 300.0f));
            if (ImGui::Begin("Appearing")) {
                table_view table("table", {.columns = COLUMNS, .rows = 4, .selectable = true});
                while (table.step()) {
                    for (usize index = table.first(); index < table.last(); ++index) {
                        const table_row row(table, index);
                        if (row.reached()) {
                            reached.push_back(index);
                        }
                    }
                }
            }
            ImGui::End();
        };
        frames(frame, body, 2);
        shown = true;
        frames(frame, body, 4);
        CHECK(reached.empty());
        // The first arrow does.
        press(frame, ImGuiKey_DownArrow, body);
        CHECK(reached.size() == 1);
    }

    TEST_CASE("table_view - #418 a keyed table's keyboard follows its row, and goes to the one that took its place") {
        kit_test::kit_test_frame frame(TABLE_DISPLAY);
        enable_keyboard();
        constexpr std::array<table_column, 1> COLUMNS = {{{.header = "Name"}}};
        std::vector<u64> keys = {11, 12, 13, 14, 15};
        std::vector<u64> reached = {};
        const std::function<void()> body = [&] {
            const table_view_props props = {
              .columns = COLUMNS,
              .rows = keys.size(),
              .size = math::vec2(400.0f, 300.0f),
              .selectable = true,
              .keyed = true,
            };
            table_view table("table", props);
            while (table.step()) {
                for (usize index = table.first(); index < table.last(); ++index) {
                    const table_row row(table, index, {.key = keys[index]});
                    if (row.reached()) {
                        reached.push_back(keys[index]);
                    }
                }
            }
        };
        frames(frame, body, 2);
        click(frame, items_of(frame, widget_kind::TABLE_ROW)[2].bounds.centre(), body);
        // A row before it goes: the keyboard is still on 13.
        keys = {12, 13, 14, 15};
        frames(frame, body, 2);
        press(frame, ImGuiKey_DownArrow, body);
        CHECK(reached == std::vector<u64>{14});
        // The keyboard's row goes: Down reaches the one in its place, then the next.
        keys = {12, 13, 15};
        frames(frame, body, 3);
        CHECK(reached == std::vector<u64>{14});
        press(frame, ImGuiKey_DownArrow, body);
        CHECK(reached == std::vector<u64>{14, 15});
        // The last one goes: the one before it is the nearest, by Up as well.
        keys = {12, 13};
        frames(frame, body, 3);
        press(frame, ImGuiKey_UpArrow, body);
        CHECK(reached == std::vector<u64>{14, 15, 13});
        press(frame, ImGuiKey_UpArrow, body);
        CHECK(reached == std::vector<u64>{14, 15, 13, 12});
    }

    TEST_CASE("table_view - #418 the arrow keys reach one row at a time, and has_keyboard() is false while typing") {
        kit_test::kit_test_frame frame(TABLE_DISPLAY);
        ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        constexpr std::array<table_column, 1> COLUMNS = {{{.header = "Name", .track = {slot_kind::FILL}}}};
        std::vector<usize> reached = {};
        bool keys = false;
        bool typing = false;
        std::string text = "cell";
        const std::function<void()> body = [&] {
            {
                table_view_props props = {};
                props.columns = COLUMNS;
                props.rows = 4;
                props.size = math::vec2(400.0f, 300.0f);
                props.selectable = true;
                table_view table("table", props);
                while (table.step()) {
                    for (usize index = table.first(); index < table.last(); ++index) {
                        const table_row row(table, index);
                        if (row.reached()) {
                            reached.push_back(index);
                        }
                        if (typing && index == 0) {
                            (void) text_field("text", text, {}, row.cell(0));
                        }
                    }
                }
                keys = table.has_keyboard();
            }
            (void) button("other", {.label = "Other"}, rect::at(math::vec2(500.0f, 20.0f), math::vec2(80.0f, 24.0f)));
        };
        const auto press_key = [&](ImGuiKey which) {
            kit_test::key(which, true);
            frames(frame, body);
            kit_test::key(which, false);
            frames(frame, body, 2);
        };
        frames(frame, body, 2);
        CHECK(keys);                    // ImGui gives a new window's first row the keyboard
        CHECK(reached.empty());         // which moves nobody onto it
        const math::vec2 at = items_of(frame, widget_kind::TABLE_ROW)[1].bounds.centre();
        frame.set_mouse(at, false);
        frames(frame, body);
        frame.set_mouse(at, true);
        frames(frame, body);
        frame.set_mouse(at, false);
        frames(frame, body, 2);
        CHECK(keys);
        CHECK(reached.empty());         // the click is a press, not the keyboard
        press_key(ImGuiKey_DownArrow);
        CHECK(reached == std::vector<usize>{2});
        press_key(ImGuiKey_UpArrow);
        press_key(ImGuiKey_UpArrow);
        CHECK(reached == std::vector<usize>{2, 1, 0});
        CHECK(keys);
        // A field typed in inside the view, then a widget beside it.
        typing = true;
        frames(frame, body, 2);
        const record_item *field = frame.kit().record().find("##text");
        REQUIRE(field != nullptr);
        ImGui::ActivateItemByID(field->id);
        ImGui::GetCurrentContext()->NavNextActivateFlags = ImGuiActivateFlags_PreferInput;
        frames(frame, body, 2);
        REQUIRE(ImGui::GetActiveID() == field->id);
        CHECK_FALSE(keys);
        // Del is the text's, all of it selected as the edit starts, and never the view's, not even as it goes down.
        kit_test::key(ImGuiKey_Delete, true);
        frames(frame, body);
        CHECK_FALSE(keys);
        CHECK(frame.kit().edits().buffer().empty());
        kit_test::key(ImGuiKey_Delete, false);
        frames(frame, body);
        CHECK_FALSE(keys);
        press_key(ImGuiKey_Escape);
        CHECK(text == "cell");
        const record_item *other = frame.kit().record().find("other");
        REQUIRE(other != nullptr);
        const math::vec2 beside = other->bounds.centre();
        frame.set_mouse(beside, false);
        frames(frame, body);
        frame.set_mouse(beside, true);
        frames(frame, body);
        frame.set_mouse(beside, false);
        frames(frame, body, 2);
        CHECK_FALSE(keys);
    }

    TEST_CASE("table_row - #417 a refused drag says why under the dragged name, while the target refuses it") {
        kit_test::kit_test_frame frame(TABLE_DISPLAY);
        table_fixture table;
        table.props.size = math::vec2(946.0f, 300.0f);
        table.props.selectable = true;
        table.props.dragSource = true;
        table.payloads = true;
        bool refused = false;
        const std::function<void()> body = [&] {
            table.draw();
            // The target, drawn after the source: the source reads what it said in the last frame.
            if (refused && dragged_tile().has_value()) {
                frame.kit().refuse_drag("Clip takes a sound file");
            }
        };
        const auto label_shown = [&](std::string_view text) {
            for (const record_item &item : frame.kit().record().items()) {
                if (item.kind == widget_kind::LABEL && frame.kit().record().text_of(item) == text) {
                    return true;
                }
            }
            return false;
        };
        frames(frame, body, 2);
        const math::vec2 from = items_of(frame, widget_kind::TABLE_ROW)[1].bounds.centre();
        frame.set_mouse(from, false);
        frames(frame, body);
        frame.set_mouse(from, true);
        frames(frame, body);
        frame.set_mouse(from + math::vec2(0.0f, 40.0f), true);
        frames(frame, body, 2);
        CHECK(label_shown("assets://board"));
        refused = true;
        frames(frame, body, 2);
        CHECK(label_shown("assets://board\nClip takes a sound file"));
        CHECK_FALSE(label_shown("assets://board"));
        refused = false;
        frames(frame, body, 2);
        CHECK(label_shown("assets://board"));
        frame.set_mouse(from + math::vec2(0.0f, 40.0f), false);
        frames(frame, body, 3);
    }

    TEST_CASE("regression - #417 a dragged name and why it is refused stay inside the window at its edges") {
        constexpr std::string_view REFUSAL = "Clip takes a sound file, and says so in a line long enough to run out";
        for (const f32 scale : {1.0f, 2.0f}) {
            CAPTURE(scale);
            const math::vec2 display = TABLE_DISPLAY * scale;
            kit_test::kit_test_frame frame(display);
            const fixed_text_metrics metrics(0.6f, scale);
            frame.kit().set_metrics(&metrics);
            frame.kit().apply_theme(kit_test::builtin("Midnight"), scale);
            table_fixture table;
            table.props.size = math::vec2(946.0f, 300.0f) * scale;
            table.props.selectable = true;
            table.props.dragSource = true;
            table.payloads = true;
            const std::function<void()> body = [&] {
                table.draw();
                if (dragged_tile().has_value()) {
                    frame.kit().refuse_drag(REFUSAL);
                }
            };
            frames(frame, body, 2);
            const math::vec2 from = items_of(frame, widget_kind::TABLE_ROW)[1].bounds.centre();
            frame.set_mouse(from, false);
            frames(frame, body);
            frame.set_mouse(from, true);
            frames(frame, body);
            const std::array<math::vec2, 4> places = {
                display * 0.5f,
                math::vec2(display.x - 4.0f, display.y * 0.5f),
                math::vec2(display.x * 0.5f, display.y - 4.0f),
                display - math::vec2(4.0f, 4.0f),
            };
            for (const math::vec2 &pointer : places) {
                CAPTURE(pointer.x);
                CAPTURE(pointer.y);
                frame.set_mouse(pointer, true);
                frames(frame, body, 3);
                const ImGuiWindow *label = nullptr;
                for (const ImGuiWindow *window : ImGui::GetCurrentContext()->Windows) {
                    if (std::string_view(window->Name).starts_with("##Tooltip_DragDrop") && window->Active) {
                        label = window;
                    }
                }
                REQUIRE(label != nullptr);
                const rect box =
                  rect::at(math::vec2(label->Pos.x, label->Pos.y), math::vec2(label->Size.x, label->Size.y));
                const ImGuiViewport &viewport = *ImGui::GetMainViewport();
                CHECK(box.min.x >= viewport.WorkPos.x);
                CHECK(box.min.y >= viewport.WorkPos.y);
                CHECK(box.max.x <= viewport.WorkPos.x + viewport.WorkSize.x);
                CHECK(box.max.y <= viewport.WorkPos.y + viewport.WorkSize.y);
                // Under the arrow or above it, never over it.
                CHECK((box.min.y >= pointer.y + 20.0f * scale || box.max.y <= pointer.y));
            }
            frame.set_mouse(from, false);
            frames(frame, body, 3);
            frame.kit().set_metrics(nullptr);
        }
    }

    TEST_CASE("table_row - a row with a payload drags out carrying it, at rest while carried, none without one") {
        kit_test::kit_test_frame frame(TABLE_DISPLAY);
        table_fixture table;
        table.props.size = math::vec2(946.0f, 300.0f);
        table.props.selectable = true;
        table.props.dragSource = true;
        table.payloads = true;
        std::optional<std::string> carried = std::nullopt;
        const std::function<void()> body = [&] {
            table.draw();
            const std::optional<std::string_view> payload = dragged_tile();
            carried = payload.has_value() ? std::optional<std::string>(std::string(*payload)) : std::nullopt;
        };
        const auto label_shown = [&](std::string_view text) {
            bool shown = false;
            for (const record_item &item : frame.kit().record().items()) {
                shown = shown || (item.kind == widget_kind::LABEL && frame.kit().record().text_of(item) == text);
            }
            return shown;
        };
        const auto drag = [&](const math::vec2 &from) {
            frame.set_mouse(from, false);
            frames(frame, body);
            frame.set_mouse(from, true);
            frames(frame, body);
            frame.set_mouse(from + math::vec2(0.0f, 40.0f), true);
            frames(frame, body, 2);
        };
        const auto let_go = [&](const math::vec2 &at) {
            frame.set_mouse(at, false);
            frames(frame, body, 3);
            wait(frame, body);
        };
        frames(frame, body, 2);
        const math::vec2 from = items_of(frame, widget_kind::TABLE_ROW)[1].bounds.centre();
        drag(from);
        REQUIRE(carried.has_value());
        CHECK(*carried == "Board");
        // The carried row is drawn at rest, never held: no dark band for the whole drag (nothing else is selected).
        CHECK(items_of(frame, widget_kind::TABLE_ROW)[1].fill == colour_token::CLEAR);
        // The kit's tooltip shows its label at the pointer; nothing activates.
        CHECK(label_shown("assets://board"));
        CHECK(table.activates.empty());
        // Let go, ImGui ends the drag once its source stopped refreshing the payload.
        let_go(from + math::vec2(0.0f, 40.0f));
        CHECK_FALSE(carried.has_value());
        // Without a label, the tooltip shows the payload itself.
        table.labelled = false;
        drag(from);
        REQUIRE(carried.has_value());
        CHECK(label_shown("Board"));
        let_go(from + math::vec2(0.0f, 40.0f));
        // A row without a payload, or a table without dragSource, starts no drag.
        table.payloads = false;
        drag(from);
        CHECK_FALSE(carried.has_value());
        let_go(from);
        table.payloads = true;
        table.props.dragSource = false;
        drag(from);
        CHECK_FALSE(carried.has_value());
        let_go(from);
    }

    TEST_CASE("table_row - runs follow one another, the run reaching the cell's end is cut and the rest not drawn") {
        kit_test::kit_test_frame frame;
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        std::string recorded = {};
        const std::array<table_column, 1> columns = {table_column{.header = "Edit", .track = {slot_kind::FILL}}};
        const std::array<text_run, 3> runs = {
            text_run{"before", colour_token::FAINT},
            text_run{" -> ", colour_token::BODY_TEXT},
            text_run{"after value", colour_token::PERSIST},
        };
        f32 width = 300.0f;
        const std::function<void()> body = [&] {
            table_view table("runs", {.columns = columns, .rows = 1, .size = math::vec2(width, 100.0f)});
            while (table.step()) {
                for (usize index = table.first(); index < table.last(); ++index) {
                    const table_row row(table, index);
                    row.runs(0, runs, type_role::LOG);
                    CHECK(row.cell(1).empty());
                }
            }
        };
        frames(frame, body, 2);
        const std::vector<record_item> rows = items_of(frame, widget_kind::TABLE_ROW);
        REQUIRE(rows.size() == 1);
        CHECK(frame.kit().record().text_of(rows[0]) == "before  ->  after value");
        // A cell that ends inside the first run: it is cut there, and the others are not drawn.
        width = 10.0f + 20.0f + 10.0f;
        frames(frame, body, 2);
        CHECK(frame.kit().record().text_of(items_of(frame, widget_kind::TABLE_ROW)[0]) == "before");
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("table_view - 10k rows submit only the shown ones, and steady frames allocate nothing") {
        kit_test::kit_test_frame frame;
        table_fixture table;
        table.synthetic = 10000;
        const std::function<void()> body = [&] {
            table.draw();
        };
        frames(frame, body, 3);
        // 576 px of rows show 20 rows of 30 (the last cut).
        CHECK(table.drawn == 20);
        frame.set_mouse(math::vec2(400.0f, 100.0f), false);
        frames(frame, body, 2);
        CONJURE_CHECK_NO_ALLOCATIONS((void) frame.frame(body));
    }

    /*=======================================================================*/
    // Empty state

    TEST_CASE("empty_state - a centred icon, line and action, the action presses, recorded with its line") {
        kit_test::kit_test_frame frame;
        bool pressed = false;
        empty_state_props props = {.icon = "entity.scene", .text = "No scene open", .action = "Open Scene"};
        bool disabled = false;
        const std::function<void()> body = [&] {
            const disabled_scope off(disabled);
            pressed = empty_state("empty", props, rect::at(math::vec2(0.0f, 0.0f), math::vec2(262.0f, 300.0f))) ||
              pressed;
        };
        frames(frame, body, 2);
        const record_item *state = frame.kit().record().find("empty");
        REQUIRE(state != nullptr);
        CHECK(state->kind == widget_kind::EMPTY_STATE);
        CHECK(frame.kit().record().text_of(*state) == "No scene open");
        CHECK(state->text == colour_token::MUTED);
        const record_item *action = frame.kit().record().find("action");
        REQUIRE(action != nullptr);
        CHECK(action->kind == widget_kind::BUTTON);
        CHECK(action->bounds.centre().x == doctest::Approx(131.0f).epsilon(0.01));
        click(frame, action->bounds.centre(), body);
        CHECK(pressed);
        // Without an action, no button; disabled, the line in DISABLED_TEXT and no press.
        pressed = false;
        props.action = {};
        frames(frame, body, 2);
        CHECK(frame.kit().record().find("action") == nullptr);
        props.action = "Open Scene";
        disabled = true;
        wait(frame, body);
        click(frame, frame.kit().record().find("action")->bounds.centre(), body);
        CHECK_FALSE(pressed);
        CHECK(frame.kit().record().find("empty")->text == colour_token::DISABLED_TEXT);
        // At the layout cursor without bounds: the space left in the window.
        disabled = false;
        const std::function<void()> fill = [&] {
            (void) empty_state("rest", {.text = "Nothing pinned"});
        };
        frames(frame, fill, 2);
        const record_item *rest = frame.kit().record().find("rest");
        REQUIRE(rest != nullptr);
        CHECK(rest->bounds == rect::at(math::vec2(0.0f, 0.0f), math::vec2(800.0f, 600.0f)));
    }

    /*=======================================================================*/
    // Review fixes

    TEST_CASE("regression - phase3a views-1 a keyed tree's drag, keyboard row and rename follow rows that shift") {
        kit_test::kit_test_frame frame;
        enable_keyboard();
        tree_fixture tree;
        tree.rows = mockup_rows();
        for (usize index = 0; index < tree.rows.size(); ++index) {
            tree.rows[index].key = 100 + index;
        }
        tree.props.keyed = true;
        tree.props.dragDrop = true;
        tree.props.size = math::vec2(262.0f, 400.0f);
        const std::function<void()> body = [&] {
            tree.draw();
        };
        // An entity created above every row between two frames (an AI client's edit, a spawn in play): each row
        // below the root moves down one, and the parents with it.
        const auto create_above = [&](u64 key) {
            for (tree_row &row : tree.rows) {
                if (row.parent != NO_VIEW_ROW && row.parent >= 1) {
                    ++row.parent;
                }
            }
            const tree_row created = {.name = "Light", .icon = "entity.group", .key = key, .parent = 0, .depth = 1};
            tree.rows.insert(tree.rows.begin() + 1, created);
        };
        const auto index_of = [&](std::string_view name) {
            for (usize index = 0; index < tree.rows.size(); ++index) {
                if (tree.rows[index].name == name) {
                    return index;
                }
            }
            return NO_VIEW_ROW;
        };
        frames(frame, body, 2);

        // The drag of Cell (19), row 6: rows shift under it, and it drops as the row it is now.
        const math::vec2 from = centre_of(frame, widget_kind::TREE_ROW, "Cell (19)");
        frame.set_mouse(from, false);
        frames(frame, body);
        frame.set_mouse(from, true);
        frames(frame, body);
        frame.set_mouse(from + math::vec2(0.0f, 12.0f), true);
        frames(frame, body);
        REQUIRE(tree.dragSource.has_value());
        CHECK(*tree.dragSource == 6);
        CHECK(tree.dragKey == std::optional<u64>(106));
        create_above(900);
        frames(frame, body);
        REQUIRE(tree.dragSource.has_value());
        CHECK(*tree.dragSource == 7);
        CHECK(tree.dragKey == std::optional<u64>(106));
        const record_item *state = item_with(frame, widget_kind::TREE_ROW, "GameState");
        REQUIRE(state != nullptr);
        const math::vec2 onto(150.0f, state->bounds.min.y + 2.0f);
        frame.set_mouse(onto, true);
        frames(frame, body, 2);
        frame.set_mouse(onto, false);
        frames(frame, body);
        REQUIRE(tree.log.drops.size() == 1);
        CHECK(tree.log.drops[0] == tree_drop{index_of("Cell (19)"), index_of("GameState"), drop_place::BEFORE});
        CHECK(tree.log.drops[0] == tree_drop{7, 3, drop_place::BEFORE});
        wait(frame, body);

        // The keyboard's row: on Cell, then a row comes above it; Down goes to the row after Cell, Enter activates the
        // row the keyboard is on wherever it is drawn now.
        click(frame, centre_of(frame, widget_kind::TREE_ROW, "Cell"), body);
        wait(frame, body);
        CHECK(tree.cursor == index_of("Cell"));
        create_above(901);
        tree.log.clear();
        press(frame, ImGuiKey_DownArrow, body);
        REQUIRE_FALSE(tree.log.selects.empty());
        CHECK(tree.log.selects.back() == tree_select{index_of("Cell (1)"), select_mode::REPLACE});
        CHECK(tree.cursor == index_of("Cell (1)"));
        create_above(902);
        press(frame, ImGuiKey_Enter, body);
        REQUIRE(tree.log.activates.size() == 1);
        CHECK(tree.log.activates[0] == index_of("Cell (1)"));

        // A rename keeps what was typed when its row moves down one: the caller names the row where it is now.
        tree.log.clear();
        tree.renameRow = index_of("Board");
        tree.renameText = "Board";
        tree.renameStart = true;
        frames(frame, body);
        CHECK(tree.log.rename.started);
        kit_test::type_text("Grid");
        frames(frame, body);
        create_above(903);
        tree.renameRow = index_of("Board");
        frames(frame, body);
        kit_test::type_text("s");
        frames(frame, body);
        press(frame, ImGuiKey_Enter, body);
        CHECK(tree.log.rename.committed);
        CHECK(tree.renameText == "Grids");

        // A tree that is not keyed reports no drag key.
        tree.props.keyed = false;
        frames(frame, body);
        CHECK_FALSE(tree.dragKey.has_value());
    }

    TEST_CASE("regression - phase3a views-2 after an expanded row whose children a filter hid, a drop stays after it") {
        kit_test::kit_test_frame frame;
        enable_keyboard();
        tree_fixture tree;
        // The hierarchy filtered by "Bo" (the hierarchy cache keeps every row with children expanded while filtering):
        // the root, Camera and Board, whose 64 children all fail the filter.
        tree.rows = {
            tree_row{
              .name = "grid_sweeper",
              .icon = "entity.scene",
              .hasChildren = true,
              .expanded = true,
              .heading = true,
            },
            tree_row{.name = "Camera", .icon = "entity.camera", .parent = 0, .depth = 1},
            tree_row{
              .name = "Board",
              .icon = "entity.group",
              .count = "64",
              .parent = 0,
              .depth = 1,
              .hasChildren = true,
              .expanded = true,
            },
        };
        tree.props.dragDrop = true;
        tree.props.size = math::vec2(262.0f, 400.0f);
        const std::function<void()> body = [&] {
            tree.draw();
        };
        frames(frame, body, 2);
        const auto row_of = [&](std::string_view name) {
            const record_item *item = item_with(frame, widget_kind::TREE_ROW, name);
            REQUIRE(item != nullptr);
            return item->bounds;
        };
        const auto drag = [&](std::string_view source, const math::vec2 &at, const rect &band) {
            const math::vec2 start = row_of(source).centre();
            frame.set_mouse(start, false);
            frames(frame, body);
            frame.set_mouse(start, true);
            frames(frame, body);
            frame.set_mouse(start + math::vec2(0.0f, 12.0f), true);
            frames(frame, body);
            frame.set_mouse(at, true);
            frames(frame, body, 2);
            const ImDrawList &list = *view_window(frame, "tree")->DrawList;
            const std::optional<rect> marker = bounds_in(list, colour_of(frame, colour_token::ACCENT), band);
            frame.set_mouse(at, false);
            frames(frame, body);
            wait(frame, body);
            return marker;
        };
        const auto band_at = [](f32 y) {
            return rect{math::vec2(0.0f, y - 1.5f), math::vec2(262.0f, y + 1.5f)};
        };

        // Board is the last row: its bottom quarter is after it, the line at its own depth, and the target a row.
        const rect board = row_of("Board");
        std::optional<rect> marker = drag("Camera", math::vec2(150.0f, board.max.y - 2.0f), band_at(board.max.y));
        REQUIRE(tree.log.drops.size() == 1);
        CHECK(tree.log.drops[0] == tree_drop{1, 2, drop_place::AFTER});
        REQUIRE(marker.has_value());
        CHECK(marker->min.x == doctest::Approx(4.0f + 6.0f + 16.0f).epsilon(0.05));

        // A sibling after it: the drop is still after Board, where the line shows, not before the sibling.
        tree.rows.push_back(tree_row{.name = "Disabled", .icon = "entity.group", .parent = 0, .depth = 1});
        frames(frame, body, 2);
        tree.log.clear();
        marker = drag("Camera", math::vec2(150.0f, board.max.y - 2.0f), band_at(board.max.y));
        REQUIRE(tree.log.drops.size() == 1);
        CHECK(tree.log.drops[0] == tree_drop{1, 2, drop_place::AFTER});
        REQUIRE(marker.has_value());
        CHECK(marker->min.x == doctest::Approx(4.0f + 6.0f + 16.0f).epsilon(0.05));

        // Right on Board, expanded with none of its children shown: the keyboard stays on it.
        click(frame, row_of("Board").centre(), body);
        wait(frame, body);
        REQUIRE(tree.cursor == 2);
        tree.log.clear();
        press(frame, ImGuiKey_RightArrow, body);
        CHECK(tree.log.selects.empty());
        CHECK(tree.log.toggles.empty());
        CHECK(tree.cursor == 2);
        // With its first child shown, Right goes to it.
        const tree_row child = {.name = "Cell", .icon = "entity.prefab", .parent = 2, .depth = 2};
        tree.rows.insert(tree.rows.begin() + 3, child);
        frames(frame, body, 2);
        press(frame, ImGuiKey_RightArrow, body);
        REQUIRE(tree.log.selects.size() == 1);
        CHECK(tree.log.selects[0] == tree_select{3, select_mode::REPLACE});
        CHECK(tree.cursor == 3);
    }

    TEST_CASE("regression - phase3a views-5 a row that takes no children never takes a drop as its first child") {
        kit_test::kit_test_frame frame;
        tree_fixture tree;
        tree.rows = mockup_rows();
        tree.props.dragDrop = true;
        tree.props.size = math::vec2(262.0f, 400.0f);
        const std::function<void()> body = [&] {
            tree.draw();
        };
        frames(frame, body, 2);
        const rect board = item_with(frame, widget_kind::TREE_ROW, "Board")->bounds;
        const auto drag = [&](const math::vec2 &at) {
            const math::vec2 start = centre_of(frame, widget_kind::TREE_ROW, "Camera");
            frame.set_mouse(start, false);
            frames(frame, body);
            frame.set_mouse(start, true);
            frames(frame, body);
            frame.set_mouse(start + math::vec2(0.0f, 12.0f), true);
            frames(frame, body);
            frame.set_mouse(at, true);
            frames(frame, body, 2);
            const ImDrawList &list = *view_window(frame, "tree")->DrawList;
            const rect band{math::vec2(0.0f, board.max.y - 1.5f), math::vec2(262.0f, board.max.y + 1.5f)};
            const std::optional<rect> marker = bounds_in(list, colour_of(frame, colour_token::ACCENT), band);
            frame.set_mouse(at, false);
            frames(frame, body);
            wait(frame, body);
            return marker;
        };
        const math::vec2 lowerPart(150.0f, board.max.y - 2.0f);

        // The expanded Board refuses children: its lower half is after it, at its depth, never before Cell.
        tree.rows[3].drops = tree_drop_flags::BEFORE | tree_drop_flags::AFTER;
        std::optional<rect> marker = drag(lowerPart);
        REQUIRE(tree.log.drops.size() == 1);
        CHECK(tree.log.drops[0] == tree_drop{1, 3, drop_place::AFTER});
        REQUIRE(marker.has_value());
        CHECK(marker->min.x == doctest::Approx(4.0f + 6.0f + 16.0f).epsilon(0.05));

        // Board takes children but its first child refuses rows beside it: no drop there, and no line.
        tree.log.clear();
        tree.rows[3].drops = tree_drop_flags::ALL;
        tree.rows[4].drops = tree_drop_flags::INSIDE | tree_drop_flags::AFTER;
        marker = drag(lowerPart);
        CHECK(tree.log.drops.empty());
        CHECK_FALSE(marker.has_value());
    }

    TEST_CASE("regression - phase3a views-10 a row not draggable is never picked up, INSIDE alone takes every drop") {
        kit_test::kit_test_frame frame;
        tree_fixture tree;
        tree.rows = mockup_rows();
        // The scene's root: never dragged, and no row goes beside it.
        tree.rows[0].draggable = false;
        tree.rows[0].drops = tree_drop_flags::INSIDE;
        tree.props.dragDrop = true;
        tree.props.size = math::vec2(262.0f, 400.0f);
        bool everDragged = false;
        const std::function<void()> body = [&] {
            tree.draw();
            everDragged = everDragged || tree.dragSource.has_value();
        };
        frames(frame, body, 2);
        const auto drag = [&](std::string_view source, const math::vec2 &at) {
            const math::vec2 start = centre_of(frame, widget_kind::TREE_ROW, source);
            frame.set_mouse(start, false);
            frames(frame, body);
            frame.set_mouse(start, true);
            frames(frame, body);
            frame.set_mouse(start + math::vec2(0.0f, 12.0f), true);
            frames(frame, body);
            frame.set_mouse(at, true);
            frames(frame, body, 2);
            frame.set_mouse(at, false);
            frames(frame, body);
            wait(frame, body);
        };
        const rect root = item_with(frame, widget_kind::TREE_ROW, "grid_sweeper")->bounds;
        const rect state = item_with(frame, widget_kind::TREE_ROW, "GameState")->bounds;

        // The root row is never picked up: no drag, no drop.
        drag("grid_sweeper", state.centre());
        CHECK_FALSE(everDragged);
        CHECK(tree.log.drops.empty());

        // A drop on its top quarter, or its bottom quarter, goes inside it.
        drag("Camera", math::vec2(150.0f, root.min.y + 2.0f));
        CHECK(everDragged);
        REQUIRE(tree.log.drops.size() == 1);
        CHECK(tree.log.drops[0] == tree_drop{1, 0, drop_place::INSIDE});
        tree.log.clear();
        drag("Camera", math::vec2(150.0f, root.max.y - 2.0f));
        REQUIRE(tree.log.drops.size() == 1);
        CHECK(tree.log.drops[0] == tree_drop{1, 0, drop_place::INSIDE});

        // A row that takes only rows after it: a drop anywhere on it goes after it.
        tree.log.clear();
        tree.rows[2].drops = tree_drop_flags::AFTER;
        drag("Camera", math::vec2(150.0f, state.min.y + 2.0f));
        REQUIRE(tree.log.drops.size() == 1);
        CHECK(tree.log.drops[0] == tree_drop{1, 2, drop_place::AFTER});
    }

    TEST_CASE("regression - phase3a views-7 a page in a view shorter than a row is one row, never a wrap") {
        kit_test::kit_test_frame frame;
        enable_keyboard();
        tree_fixture tree;
        tree.count = 40;
        // Squeezed to 15 px, less than a row (22).
        tree.props.size = math::vec2(262.0f, 15.0f);
        const std::function<void()> body = [&] {
            tree.draw();
        };
        frames(frame, body, 2);
        click(frame, math::vec2(100.0f, 7.0f), body);
        wait(frame, body);
        REQUIRE(tree.keyboard);
        press(frame, ImGuiKey_End, body);
        CHECK(tree.cursor == 39);
        tree.log.clear();
        press(frame, ImGuiKey_PageUp, body);
        press(frame, ImGuiKey_PageDown, body);
        REQUIRE(tree.log.selects.size() == 2);
        CHECK(tree.log.selects[0] == tree_select{38, select_mode::REPLACE});
        CHECK(tree.log.selects[1] == tree_select{39, select_mode::REPLACE});
        press(frame, ImGuiKey_Home, body);
        press(frame, ImGuiKey_PageDown, body);
        CHECK(tree.cursor == 1);
    }

    TEST_CASE("regression - phase3a views-8 a disabled tree has no keyboard and takes no key and no drop") {
        kit_test::kit_test_frame frame;
        enable_keyboard();
        tree_fixture tree;
        tree.rows = mockup_rows();
        tree.props.dragDrop = true;
        tree.props.size = math::vec2(262.0f, 400.0f);
        const std::function<void()> body = [&] {
            tree.draw();
        };
        frames(frame, body, 2);
        click(frame, centre_of(frame, widget_kind::TREE_ROW, "Camera"), body);
        wait(frame, body);
        REQUIRE(tree.keyboard);
        // Disabled while it has the keyboard: the panel's keys stop, and the view's keys do nothing.
        tree.disabled = true;
        frames(frame, body, 2);
        CHECK_FALSE(tree.keyboard);
        tree.log.clear();
        press(frame, ImGuiKey_DownArrow, body);
        press(frame, ImGuiKey_Enter, body);
        CHECK(tree.log.selects.empty());
        CHECK(tree.log.activates.empty());

        // A drag begun before the tree was disabled drops nothing on it.
        tree.disabled = false;
        wait(frame, body);
        const math::vec2 start = centre_of(frame, widget_kind::TREE_ROW, "Camera");
        const math::vec2 onto = centre_of(frame, widget_kind::TREE_ROW, "GameState");
        frame.set_mouse(start, false);
        frames(frame, body);
        frame.set_mouse(start, true);
        frames(frame, body);
        frame.set_mouse(start + math::vec2(0.0f, 12.0f), true);
        frames(frame, body);
        REQUIRE(tree.dragSource.has_value());
        tree.disabled = true;
        frame.set_mouse(onto, true);
        frames(frame, body, 2);
        CHECK_FALSE(tree.dragSource.has_value());
        frame.set_mouse(onto, false);
        frames(frame, body, 2);
        CHECK(tree.log.drops.empty());
    }

    TEST_CASE("regression - phase3a views-4 a message of several lines draws one line in its row, whole in a tooltip") {
        kit_test::kit_test_frame frame;
        load_fonts(frame);
        list_fixture list;
        list.props.look = list_look::LOG;
        list.props.size = math::vec2(500.0f, 100.0f);
        const std::string message = "NullReferenceException\n  at Board.Reveal()\n  at GameState.Tick()";
        list.lines = {
            log_line{"12:03:20.211", "script", message, core::log_level::ERR},
            log_line{"12:03:20.300", "script", "next", core::log_level::INFO},
            log_line{"12:03:20.400", "script", "after", core::log_level::INFO},
        };
        const std::function<void()> body = [&] {
            list.draw();
        };
        frames(frame, body, 2);
        const std::vector<record_item> rows = items_of(frame, widget_kind::LOG_ROW);
        REQUIRE(rows.size() == 3);
        // Recorded whole.
        const std::string_view recorded = frame.kit().record().text_of(rows[0]);
        CHECK(recorded.ends_with(message));
        // Every vertex in the error colour (the level's label and the message) lies inside the first row: one line.
        const ImDrawList &drawn = *view_window(frame, "log")->DrawList;
        const theme_colour error = colour_of(frame, colour_token::ERR);
        const usize everywhere = vertices_in(drawn, error, rect::at(math::vec2(-1000.0f), math::vec2(4000.0f)));
        const rect row{rows[0].bounds.min - math::vec2(0.0f, 0.5f), rows[0].bounds.max + math::vec2(0.0f, 0.5f)};
        CHECK(everywhere > 0);
        CHECK(vertices_in(drawn, error, row) == everywhere);
        // Its first line ends in the ellipsis: the U+2026 glyph is drawn in the row.
        const ImFontGlyph *ellipsis =
          frame.kit().type().font(type_role::LOG)->FindGlyphNoFallback(static_cast<ImWchar>(0x2026));
        REQUIRE(ellipsis != nullptr);
        usize ellipses = 0;
        for (const ImDrawVert &vertex : drawn.VtxBuffer) {
            const bool inRow = vertex.pos.y >= row.min.y && vertex.pos.y <= row.max.y;
            ellipses += inRow && vertex.uv.x == ellipsis->U0 && vertex.uv.y == ellipsis->V0 ? 1 : 0;
        }
        CHECK(ellipses == 1);
        // Resting on it shows the message whole, though none of its lines is wider than the column.
        frame.set_mouse(rows[0].bounds.centre(), false);
        frames(frame, body, 40);
        bool shown = false;
        for (const record_item &item : frame.kit().record().items()) {
            shown = shown || (item.kind == widget_kind::LABEL && frame.kit().record().text_of(item) == message);
        }
        CHECK(shown);
        // A line of one line that fits shows none.
        frame.set_mouse(items_of(frame, widget_kind::LOG_ROW)[1].bounds.centre(), false);
        frames(frame, body, 40);
        CHECK(items_of(frame, widget_kind::LABEL).empty());
    }

    TEST_CASE("list_view - a following list keeps following when the view gets shorter or taller") {
        kit_test::kit_test_frame frame;
        list_fixture list;
        list.props.look = list_look::LOG;
        list.props.follow = true;
        list.props.size = math::vec2(400.0f, 190.0f);
        list.lines.assign(40, log_line{"12:00:00.000", "game", "tick", core::log_level::INFO});
        const std::function<void()> body = [&] {
            list.draw();
        };
        frames(frame, body, 3);
        REQUIRE(view_window(frame, "log")->Scroll.y == doctest::Approx(view_window(frame, "log")->ScrollMax.y));
        // The bottom dock's splitter makes the view 100 px shorter: it stays at its bottom and follows new lines.
        list.props.size = math::vec2(400.0f, 90.0f);
        frames(frame, body, 3);
        const ImGuiWindow *window = view_window(frame, "log");
        CHECK(window->ScrollMax.y > 0.0f);
        CHECK(window->Scroll.y == doctest::Approx(window->ScrollMax.y));
        list.lines.resize(60, log_line{"12:00:01.000", "game", "tock", core::log_level::INFO});
        frames(frame, body, 3);
        window = view_window(frame, "log");
        CHECK(window->Scroll.y == doctest::Approx(60.0f * 19.0f - window->InnerRect.GetHeight()));
        // Taller again, then more lines: still at its bottom.
        list.props.size = math::vec2(400.0f, 300.0f);
        frames(frame, body, 3);
        list.lines.resize(80, log_line{"12:00:02.000", "game", "tick", core::log_level::INFO});
        frames(frame, body, 3);
        window = view_window(frame, "log");
        CHECK(window->Scroll.y == doctest::Approx(window->ScrollMax.y));
        // Scrolled up by the user, then made shorter: it stays where the user put it.
        frame.set_mouse(math::vec2(200.0f, 100.0f), false);
        frames(frame, body);
        ImGui::GetIO().AddMouseWheelEvent(0.0f, 3.0f);
        frames(frame, body, 2);
        const f32 held = view_window(frame, "log")->Scroll.y;
        REQUIRE(held < view_window(frame, "log")->ScrollMax.y);
        list.props.size = math::vec2(400.0f, 200.0f);
        frames(frame, body, 2);
        list.lines.resize(90, log_line{"12:00:03.000", "game", "tock", core::log_level::INFO});
        frames(frame, body, 3);
        CHECK(view_window(frame, "log")->Scroll.y == doctest::Approx(held));
    }

    TEST_CASE("regression - #272 a growing log follows rows added while resizing or returning to its tab") {
        kit_test::kit_test_frame frame;
        list_fixture list;
        list.props.look = list_look::LOG;
        list.props.follow = true;
        list.props.size = math::vec2(400.0f, 90.0f);
        const log_line line = {"12:00:00.000", "game", "tick", core::log_level::INFO};
        list.lines.assign(40, line);
        const std::function<void()> body = [&] {
            list.draw();
        };
        frame.set_mouse(math::vec2(200.0f, 50.0f), false);
        frames(frame, body, 3);
        const ImGuiWindow &window = CONJURE_REQUIRE_NOT_NULL(view_window(frame, "log"));
        CHECK(window.ScrollMax.y > 0.0f);
        CHECK(window.Scroll.y == doctest::Approx(window.ScrollMax.y));

        SUBCASE("the splitter moves while lines arrive") {
            list.props.size.y = 220.0f;
        }
        SUBCASE("the dock grows while another tab is visible") {
            list.props.size.y = 300.0f;
            frames(frame, [] {}, 3);
            CHECK_FALSE(window.Active);
        }
        SUBCASE("the taller view has room for all the old lines") {
            list.lines.resize(10);
            frames(frame, body, 3);
            CHECK(window.ScrollMax.y > 0.0f);
            list.props.size.y = 260.0f;
        }

        list.lines.resize(80, line);
        frames(frame, body);
        CHECK(window.Scroll.y == doctest::Approx(80.0f * 19.0f - window.InnerRect.GetHeight()));
        frames(frame, body, 2);
        CHECK(window.Scroll.y == doctest::Approx(window.ScrollMax.y));
        CHECK(list.atBottom);

        // Wheeling down at the end in a burst of lines must not leave the log behind the burst.
        list.props.size.y += 30.0f;
        list.lines.resize(90, line);
        frames(frame, body);
        ImGui::GetIO().AddMouseWheelEvent(0.0f, -1.0f);
        frames(frame, body, 3);
        CHECK(window.Scroll.y == doctest::Approx(window.ScrollMax.y));
        CHECK(list.atBottom);

        // Wheeling up pauses following, even if the panel then grows again with more lines.
        ImGui::GetIO().AddMouseWheelEvent(0.0f, 3.0f);
        frames(frame, body, 2);
        const f32 held = window.Scroll.y;
        CHECK(held < window.ScrollMax.y);
        list.props.size.y += 50.0f;
        list.lines.resize(100, line);
        frames(frame, body, 3);
        CHECK(window.Scroll.y == doctest::Approx(held));
        CHECK_FALSE(list.atBottom);
        ImGui::GetIO().AddMouseWheelEvent(0.0f, -100.0f);
        frames(frame, body, 2);
        list.lines.resize(120, line);
        frames(frame, body, 3);
        CHECK(window.Scroll.y == doctest::Approx(window.ScrollMax.y));
        CHECK(list.atBottom);
    }

    TEST_CASE("regression - phase3a views-3 a double click on a grip gives the track back, the second press held") {
        kit_test::kit_test_frame frame(TABLE_DISPLAY);
        table_fixture table;
        table.props.size = math::vec2(946.0f, 300.0f);
        const std::function<void()> body = [&] {
            table.draw();
        };
        frames(frame, body, 2);
        // Narrowed to the least width first.
        const math::vec2 from = all_grips(frame)[0].bounds.centre();
        frame.set_mouse(from, false);
        frames(frame, body, 2);
        frame.set_mouse(from, true);
        frames(frame, body);
        frame.set_mouse(from - math::vec2(400.0f, 0.0f), true);
        frames(frame, body, 2);
        frame.set_mouse(from - math::vec2(400.0f, 0.0f), false);
        frames(frame, body, 2);
        REQUIRE(items_of(frame, widget_kind::TABLE_HEADER)[0].bounds.width() == doctest::Approx(TABLE_MIN_COLUMN));
        wait(frame, body);

        // A double click whose second press stays down for several frames, as a real press does (80 to 150 ms).
        const math::vec2 back = all_grips(frame)[0].bounds.centre();
        click(frame, back, body);
        frame.set_mouse(back, true);
        frames(frame, body, 6);
        frame.set_mouse(back, false);
        frames(frame, body, 2);
        CHECK(items_of(frame, widget_kind::TABLE_HEADER)[0].bounds.width() == doctest::Approx(150.0f));

        // A drag after it resizes from the track.
        wait(frame, body);
        const math::vec2 again = all_grips(frame)[0].bounds.centre();
        frame.set_mouse(again, false);
        frames(frame, body, 2);
        frame.set_mouse(again, true);
        frames(frame, body);
        frame.set_mouse(again + math::vec2(40.0f, 0.0f), true);
        frames(frame, body, 2);
        frame.set_mouse(again + math::vec2(40.0f, 0.0f), false);
        frames(frame, body, 2);
        CHECK(items_of(frame, widget_kind::TABLE_HEADER)[0].bounds.width() == doctest::Approx(190.0f));
    }

    TEST_CASE("regression - phase3a views-9 two tables in one window give their headers distinct ids") {
        kit_test::kit_test_frame frame(TABLE_DISPLAY);
        table_fixture pins;
        pins.props.size = math::vec2(946.0f, 150.0f);
        table_fixture skipped;
        skipped.key = "skipped";
        skipped.props.size = math::vec2(946.0f, 150.0f);
        const std::function<void()> body = [&] {
            pins.draw();
            skipped.draw();
        };
        frames(frame, body, 2);
        std::set<u32> ids = {};
        usize interactive = 0;
        for (const record_item &item : items_of(frame, widget_kind::TABLE_HEADER)) {
            if (item.id == 0) {
                continue;
            }
            ids.insert(item.id);
            ++interactive;
        }
        // Five header cells and two grips a table, each with an id.
        CHECK(interactive == 14);
        CHECK(ids.size() == interactive);
        // Resting on the first table's Entity header: ImGui counts one item with that id, so it flags no conflict.
        const std::vector<record_item> headers = items_of(frame, widget_kind::TABLE_HEADER);
        frame.set_mouse(headers[0].bounds.centre(), false);
        frames(frame, body, 3);
        CHECK(ImGui::GetCurrentContext()->HoveredIdPreviousFrameItemCount == 1);
    }

    TEST_CASE("regression - phase3a views-15 a table whose rows are clipped away still draws its header's cells") {
        kit_test::kit_test_frame frame(math::vec2(1000.0f, 300.0f));
        table_fixture table;
        table.props.size = math::vec2(946.0f, 200.0f);
        const std::function<void()> body = [&] {
            // The header straddles the window's bottom edge; the rows' window lies wholly below it.
            ImGui::SetCursorScreenPos(ImVec2(0.0f, 290.0f));
            table.draw();
        };
        frames(frame, body, 3);
        CHECK(table.drawn == 0);
        usize cells = 0;
        for (const record_item &item : items_of(frame, widget_kind::TABLE_HEADER)) {
            cells += frame.kit().record().key_of(item) == "header" ? 1u : 0u;
        }
        CHECK(cells == 5);
        CHECK(all_grips(frame).size() == 2);
        const record_item *entity = item_with(frame, widget_kind::TABLE_HEADER, "Entity");
        REQUIRE(entity != nullptr);
        CHECK(entity->bounds.min.x == doctest::Approx(10.0f));
        CHECK(entity->bounds.width() == doctest::Approx(150.0f));
    }

    /*=======================================================================*/
    // Enforcement

    TEST_CASE("views - zero canary vertices and zero stock items in every built-in theme at 100 and 150 % "
      "[kit_conformance]") {
        kit_test::kit_test_frame frame;
        frame.kit().set_canary_enabled(true);
        enable_keyboard();
        tree_fixture tree;
        tree.rows = mockup_rows();
        tree.props.size = math::vec2(0.0f, 180.0f);
        tree.props.dragDrop = true;
        tree.props.multiSelect = true;
        list_fixture log;
        log.props.look = list_look::LOG;
        log.props.size = math::vec2(0.0f, 90.0f);
        log.lines = {
            log_line{"12:02:41.118", "engine", "startup", core::log_level::INFO},
            log_line{"12:03:14.508", "audio", "clip not imported yet", core::log_level::WARN},
            log_line{"12:03:15.000", "editor", "persist failed", core::log_level::ERR},
        };
        list_fixture history;
        history.props.look = list_look::HISTORY;
        history.props.size = math::vec2(0.0f, 80.0f);
        history.entries = {
            history_entry{.label = "Create Entity", .detail = "inspector"},
            history_entry{.label = "Move Cell (19)", .detail = "gizmo drag", .current = true},
            history_entry{.label = "Rename Board", .undone = true},
        };
        table_fixture table;
        table.props.size = math::vec2(0.0f, 150.0f);
        table.props.selectable = true;
        table.props.sort = table_sort{0, sort_direction::ASCENDING};
        table.selected = 0;
        const std::function<void()> body = [&] {
            const stock_canary_scope canary;
            tree.draw();
            log.draw();
            history.draw();
            table.draw();
            (void) empty_state("empty", {.icon = "entity.scene", .text = "No scene open", .action = "Open Scene"});
        };
        kit_test::kit_probe_scope probe;
        frames(frame, body, 2);
        // A row under the pointer and the keyboard's row with its ring, and a rename open.
        click(frame, centre_of(frame, widget_kind::TREE_ROW, "Camera"), body);
        press(frame, ImGuiKey_DownArrow, body);
        tree.renameRow = 7;
        tree.renameText = "Cell (20)";
        tree.renameStart = true;
        frame.set_mouse(centre_of(frame, widget_kind::TREE_ROW, "Board"), false);
        frames(frame, body, 2);
        for (const std::string_view name : kit_test::builtin_theme_names()) {
            for (const f32 scale : SCALES) {
                CAPTURE(name);
                CAPTURE(scale);
                frame.kit().apply_theme(kit_test::builtin(name), scale);
                frames(frame, body, 2);
                probe.reset();
                frames(frame, body);
                CHECK(frame.last_canary().vertices == 0);
                CHECK(kit_test::canary_vertices() == 0);
                CHECK(probe.stock_items() == 0);
                CHECK(probe.kit_items() > 0);
                CHECK_FALSE(items_of(frame, widget_kind::TREE_ROW).empty());
                CHECK_FALSE(items_of(frame, widget_kind::LOG_ROW).empty());
                CHECK_FALSE(items_of(frame, widget_kind::HISTORY_ROW).empty());
                CHECK_FALSE(items_of(frame, widget_kind::TABLE_ROW).empty());
                CHECK(frame.kit().record().find("empty") != nullptr);
            }
        }
        frame.kit().apply_theme(kit_test::builtin("Midnight"));
    }

    TEST_CASE("arrange_tree_row - iconSpace keeps an icon's column for a row without one, so names line up") {
        const fixed_text_metrics metrics;
        const token_set tokens = make_token_set(kit_test::builtin("Midnight"));
        const rect area = rect::at(math::vec2(0.0f, 0.0f), math::vec2(262.0f, 22.0f));
        const tree_row typedRow = {.name = "Camera", .icon = "entity.camera"};
        const tree_row_parts typed = arrange_tree_row(typedRow, area, metrics, tokens);
        const tree_row_parts plain = arrange_tree_row({.name = "Plain", .iconSpace = true}, area, metrics, tokens);
        const tree_row_parts loose = arrange_tree_row({.name = "Loose"}, area, metrics, tokens);
        // The plain row's name starts where the typed row's does, and it draws no icon.
        CHECK(plain.name.min.x == typed.name.min.x);
        CHECK(plain.icon.empty());
        // Without iconSpace the name moves into the icon's column.
        CHECK(loose.name.min.x == typed.name.min.x - tokens.px(metric::ICON) - tokens.px(metric::GAP_ROW));
        // An icon given wins: iconSpace changes nothing then.
        const tree_row_parts both = arrange_tree_row(
          {.name = "Camera", .icon = "entity.camera", .iconSpace = true},
          area,
          metrics,
          tokens
        );
        CHECK(both == typed);
    }

    TEST_CASE("tree_view - a drop marker takes the ink of each row it lies over and shows there in every theme") {
        kit_test::kit_test_frame frame;
        std::vector<tree_row> rows = {
            {.name = "Above", .icon = "entity.group", .parent = NO_VIEW_ROW},
            {.name = "Picked", .icon = "entity.group", .parent = NO_VIEW_ROW, .selected = true},
            {.name = "Below", .icon = "entity.group", .parent = NO_VIEW_ROW},
            {.name = "Last", .icon = "entity.group", .parent = NO_VIEW_ROW, .selected = true},
        };
        usize previewRow = NO_VIEW_ROW;
        drop_place previewPlace = drop_place::BEFORE;
        bool previewing = false;
        const std::function<void()> body = [&] {
            tree_view view("tree", {.rows = rows.size(), .size = math::vec2(262.0f, 200.0f), .dragDrop = true});
            if (previewing) {
                view.preview_drop(previewRow, previewPlace);
            }
            while (view.step()) {
                for (usize index = view.first(); index < view.last(); ++index) {
                    view.row(index, rows[index]);
                }
            }
        };
        // The pixel the marker paints in the middle of the rows, one pixel row above or below a border.
        const auto marker_at = [&](f32 border, bool above) {
            const testing::soft_raster raster = kit_test::rasterise_last_frame(frame);
            return pixel_of(raster, math::vec2(150.0f, above ? border - 1.0f : border));
        };
        for (const std::string_view name : kit_test::builtin_theme_names()) {
            CAPTURE(name);
            frame.kit().apply_theme(kit_test::builtin(name));
            previewing = false;
            frames(frame, body, 2);
            const theme_colour line = colour_of(frame, colour_token::DROP_LINE);
            const theme_colour ink = colour_of(frame, colour_token::ACCENT_TEXT);
            // Each ink reads on the fill under it: the line on a clear row's panel, accentText on the selection.
            CHECK(theme_contrast_ratio(line, colour_of(frame, colour_token::PANEL)) >= MIN_DROP_LINE_CONTRAST);
            CHECK(theme_contrast_ratio(ink, colour_of(frame, colour_token::ACCENT_SOFT)) >= MIN_TEXT_CONTRAST);
            const rect picked = item_with(frame, widget_kind::TREE_ROW, "Picked")->bounds;
            const rect below = item_with(frame, widget_kind::TREE_ROW, "Below")->bounds;
            const rect last = item_with(frame, widget_kind::TREE_ROW, "Last")->bounds;
            previewing = true;

            // Before Picked: its upper half over Above (clear) in the line, its lower half over Picked in accentText.
            previewRow = 1;
            previewPlace = drop_place::BEFORE;
            frames(frame, body);
            CHECK(same_colour(marker_at(picked.min.y, true), line));
            CHECK(same_colour(marker_at(picked.min.y, false), ink));
            // After Picked: the other way round, over Below.
            previewPlace = drop_place::AFTER;
            frames(frame, body);
            CHECK(same_colour(marker_at(picked.max.y, true), ink));
            CHECK(same_colour(marker_at(picked.max.y, false), line));
            // Inside Picked: an outline in accentText its own width inside the selected fill, which shows on both its
            // sides (3.16.12: at the fill's edge it only made the row look smaller on High contrast's yellow); inside
            // Below, one in the line.
            previewPlace = drop_place::INSIDE;
            frames(frame, body);
            CHECK(same_colour(marker_at(picked.min.y, false), colour_of(frame, colour_token::ACCENT_SOFT)));
            CHECK(same_colour(marker_at(picked.min.y + 2.0f, false), ink));
            previewRow = 2;
            frames(frame, body);
            CHECK(same_colour(marker_at(below.min.y, false), line));
            // At the end, after the selected last row: accentText over it, the line below it over the panel.
            previewRow = NO_VIEW_ROW;
            previewPlace = drop_place::END;
            frames(frame, body);
            CHECK(same_colour(marker_at(last.max.y, true), ink));
            CHECK(same_colour(marker_at(last.max.y, false), line));
        }
        frame.kit().apply_theme(kit_test::builtin("Midnight"));
    }

    TEST_CASE("regression - phase3b v8 High contrast's drop line shows on a selected row, whose fill is its accent") {
        // High contrast's accent and accentSoft are one yellow: a marker drawn in accent vanished into a selected row.
        kit_test::kit_test_frame frame;
        frame.kit().apply_theme(kit_test::builtin("High contrast"));
        std::vector<tree_row> rows = {
            {.name = "Above", .parent = NO_VIEW_ROW},
            {.name = "Picked", .parent = NO_VIEW_ROW, .selected = true},
        };
        const std::function<void()> body = [&] {
            tree_view view("tree", {.rows = rows.size(), .size = math::vec2(262.0f, 100.0f), .dragDrop = true});
            view.preview_drop(1, drop_place::BEFORE);
            while (view.step()) {
                for (usize index = view.first(); index < view.last(); ++index) {
                    view.row(index, rows[index]);
                }
            }
        };
        frames(frame, body, 2);
        const theme_colour fill = colour_of(frame, colour_token::ACCENT_SOFT);
        CHECK(colour_of(frame, colour_token::ACCENT) == fill);
        const record_item *picked = item_with(frame, widget_kind::TREE_ROW, "Picked");
        REQUIRE(picked != nullptr);
        // The marker's half over the selected row stands 3:1 or more from the row's fill all along it.
        const testing::soft_raster raster = kit_test::rasterise_last_frame(frame);
        for (f32 x = 20.0f; x < 250.0f; x += 10.0f) {
            CAPTURE(x);
            const theme_colour shown = pixel_of(raster, math::vec2(x, picked->bounds.min.y));
            CHECK(theme_contrast_ratio(shown, fill) >= MIN_DROP_LINE_CONTRAST);
        }
    }

    TEST_CASE("tree_view - a dimmed row's name and icon, every paint of the icon, take DIMMED_TEXT, muted hovered") {
        kit_test::kit_test_frame frame;
        std::vector<tree_row> rows = {
            {.name = "Live prefab", .icon = "entity.prefab", .parent = NO_VIEW_ROW},
            {.name = "Asleep prefab", .icon = "entity.prefab", .parent = NO_VIEW_ROW, .dimmed = true},
            {.name = "Asleep group", .icon = "entity.group", .parent = NO_VIEW_ROW, .dimmed = true},
        };
        const std::function<void()> body = [&] {
            tree_view view("tree", {.rows = rows.size(), .size = math::vec2(262.0f, 120.0f)});
            while (view.step()) {
                for (usize index = view.first(); index < view.last(); ++index) {
                    view.row(index, rows[index]);
                }
            }
        };
        const token_set &tokens = frame.kit().tokens();
        const auto icon_of = [&](std::string_view name) {
            const record_item *item = item_with(frame, widget_kind::TREE_ROW, name);
            REQUIRE(item != nullptr);
            const tree_row_parts parts = arrange_tree_row(rows[0], item->bounds, frame.kit().metrics(), tokens);
            return parts.icon;
        };
        // The opaque colours of the vertices inside an icon's square.
        const auto icon_colours = [&](std::string_view name) {
            const rect icon = icon_of(name);
            std::set<ImU32> colours = {};
            for (const ImDrawVert &vertex : view_window(frame, "tree")->DrawList->VtxBuffer) {
                const bool inside = vertex.pos.x >= icon.min.x && vertex.pos.x <= icon.max.x &&
                  vertex.pos.y >= icon.min.y && vertex.pos.y <= icon.max.y;
                if (inside && ((vertex.col >> IM_COL32_A_SHIFT) & 0xFFu) == 0xFFu) {
                    colours.insert(vertex.col);
                }
            }
            return colours;
        };
        for (const std::string_view name : kit_test::builtin_theme_names()) {
            CAPTURE(name);
            frame.kit().apply_theme(kit_test::builtin(name));
            frame.set_mouse(math::vec2(600.0f, 500.0f), false);
            frames(frame, body, 2);
            const ImU32 dimmed = packed(colour_of(frame, colour_token::DIMMED_TEXT));
            // A live prefab's icon keeps its own paint; a dimmed one's every paint is the dimmed ink, as its name.
            CHECK(icon_colours("Live prefab") == std::set<ImU32>{packed(colour_of(frame, colour_token::PREFAB))});
            CHECK(icon_colours("Asleep prefab") == std::set<ImU32>{dimmed});
            CHECK(icon_colours("Asleep group") == std::set<ImU32>{dimmed});
            CHECK(item_with(frame, widget_kind::TREE_ROW, "Asleep prefab")->text == colour_token::DIMMED_TEXT);
            // The dimmed ink reads as an icon on the panel the rows sit on.
            const theme_colour panel = colour_of(frame, colour_token::PANEL);
            CHECK(theme_contrast_ratio(colour_of(frame, colour_token::DIMMED_TEXT), panel) >= MIN_ICON_CONTRAST);
            // Under the pointer both take muted, which reads on the hovered fill.
            frame.set_mouse(item_with(frame, widget_kind::TREE_ROW, "Asleep group")->bounds.centre(), false);
            frames(frame, body, 2);
            CHECK(icon_colours("Asleep group") == std::set<ImU32>{packed(colour_of(frame, colour_token::MUTED))});
            CHECK(item_with(frame, widget_kind::TREE_ROW, "Asleep group")->text == colour_token::MUTED);
        }
        frame.kit().apply_theme(kit_test::builtin("Midnight"));
    }

    TEST_CASE("regression - phase3b v8 the rename field leaves a gap after the type icon, its text a padding on") {
        kit_test::kit_test_frame frame;
        tree_fixture tree;
        tree.rows = {
            {.name = "Typed", .icon = "entity.camera"},
            {.name = "Plain", .iconSpace = true},
        };
        tree.props.size = math::vec2(262.0f, 100.0f);
        const std::function<void()> body = [&] {
            tree.draw();
        };
        frames(frame, body, 2);
        const token_set &tokens = frame.kit().tokens();
        for (const usize row : {usize{0}, usize{1}}) {
            CAPTURE(row);
            const record_item *item = item_with(frame, widget_kind::TREE_ROW, tree.rows[row].name);
            REQUIRE(item != nullptr);
            const tree_row_parts parts = arrange_tree_row(tree.rows[row], item->bounds, frame.kit().metrics(), tokens);
            tree.renameRow = row;
            tree.renameText = std::string(tree.rows[row].name);
            tree.renameStart = true;
            frames(frame, body, 2);
            const record_item *field = frame.kit().record().find("##rename");
            REQUIRE(field != nullptr);
            // The icon's column ends GAP_ROW before the name: the field starts GAP_ICON_TEXT after it, never on it.
            const f32 column = parts.name.min.x - tokens.px(metric::GAP_ROW);
            CHECK(field->bounds.min.x == column + tokens.px(metric::GAP_ICON_TEXT));
            if (!parts.icon.empty()) {
                CHECK(field->bounds.min.x - parts.icon.max.x >= tokens.px(metric::GAP_ICON_TEXT));
            }
            press(frame, ImGuiKey_Escape, body);
            REQUIRE_FALSE(tree.renameRow.has_value());
        }
    }

    TEST_CASE("tree_view - a row's hint shows over its trailing parts after ImGui's delay, never over its name") {
        kit_test::kit_test_frame frame;
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        tree_fixture tree;
        tree.rows = {
            {.name = "Cell", .badge = "2 pinned", .hint = "Pinned: kept when play stops", .changed = true},
            {.name = "Plain"},
        };
        tree.props.size = math::vec2(262.0f, 100.0f);
        const std::function<void()> body = [&] {
            tree.draw();
        };
        const auto shown = [&] {
            for (const record_item &item : frame.kit().record().items()) {
                if (item.kind == widget_kind::LABEL && frame.kit().record().text_of(item) == tree.rows[0].hint) {
                    return true;
                }
            }
            return false;
        };
        frames(frame, body, 2);
        const record_item *row = item_with(frame, widget_kind::TREE_ROW, "Cell");
        REQUIRE(row != nullptr);
        const tree_row_parts parts = arrange_tree_row(tree.rows[0], row->bounds, metrics, frame.kit().tokens());
        frame.set_mouse(parts.dot.centre(), false);
        frames(frame, body, 40);
        CHECK(shown());
        frame.set_mouse(parts.badge.centre(), false);
        frames(frame, body, 40);
        CHECK(shown());
        frame.set_mouse(parts.name.centre(), false);
        frames(frame, body, 40);
        CHECK_FALSE(shown());
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("tree_view - a right click reports where it was released, for the caller's menu") {
        kit_test::kit_test_frame frame;
        tree_view_events events = {};
        const std::function<void()> body = [&] {
            tree_view view("tree", {.rows = 3, .size = math::vec2(262.0f, 200.0f)});
            while (view.step()) {
                for (usize index = view.first(); index < view.last(); ++index) {
                    view.row(index, synthetic_row(index));
                }
            }
            if (view.events().context.has_value()) {
                events = view.events();
            }
        };
        frames(frame, body, 2);
        const math::vec2 onRow = centre_of(frame, widget_kind::TREE_ROW, "Board");
        right_click(frame, onRow, body);
        REQUIRE(events.context.has_value());
        CHECK(*events.context == 1);
        CHECK(events.contextAt == onRow);
        const math::vec2 belowRows(100.0f, 150.0f);
        events = {};
        right_click(frame, belowRows, body);
        REQUIRE(events.context.has_value());
        CHECK(*events.context == NO_VIEW_ROW);
        CHECK(events.contextAt == belowRows);
    }

    TEST_CASE("table_row - hint shows a cell's whole text in a tooltip while the pointer rests on that cell") {
        kit_test::kit_test_frame frame(TABLE_DISPLAY);
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        constexpr std::array<table_column, 2> COLUMNS = {{
            {.header = "Entity", .track = {slot_kind::FIXED, 150.0f}},
            {.header = "Reason", .track = {slot_kind::FILL, 0.0f, 1.0f}},
        }};
        const std::string message = "the value could not be applied: the component was removed during play";
        const std::function<void()> body = [&] {
            table_view table("table", {.columns = COLUMNS, .rows = 1, .size = math::vec2(400.0f, 100.0f)});
            while (table.step()) {
                for (usize index = table.first(); index < table.last(); ++index) {
                    const table_row row(table, index);
                    row.text(0, "Cell");
                    row.text(1, message);
                    row.hint(1, message);
                    row.hint(0, {});
                }
            }
        };
        const auto shown = [&] {
            for (const record_item &item : frame.kit().record().items()) {
                if (item.kind == widget_kind::LABEL && frame.kit().record().text_of(item) == message) {
                    return true;
                }
            }
            return false;
        };
        frames(frame, body, 2);
        const record_item *row = item_with(frame, widget_kind::TABLE_ROW, "Cell");
        REQUIRE(row != nullptr);
        // Over the reason's cell: the message whole, after the delay.
        frame.set_mouse(math::vec2(300.0f, row->bounds.centre().y), false);
        frames(frame, body, 40);
        CHECK(shown());
        // Over the entity's cell, which has no hint: none.
        frame.set_mouse(math::vec2(60.0f, row->bounds.centre().y), false);
        frames(frame, body, 40);
        CHECK_FALSE(shown());
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("tree_view - an external target takes only the named tree's key once on release") {
        kit_test::kit_test_frame frame;
        auto rows = mockup_rows();
        for (usize index = 0; index < rows.size(); ++index) {
            rows[index].key = 100 + index;
        }
        const rect slot = rect::at(math::vec2(330.0f, 100.0f), math::vec2(180.0f, 26.0f));
        std::vector<u64> received = {};
        const std::function<void()> body = [&] {
            u32 source = 0;
            {
                tree_view view("tree", {.rows = rows.size(), .size = math::vec2(262.0f, 300.0f), .dragDrop = true,
                  .keyed = true});
                source = view.source_id();
                while (view.step()) {
                    for (usize index = view.first(); index < view.last(); ++index) {
                        view.row(index, rows[index]);
                    }
                }
            }
            CHECK_FALSE(drop_tree_row(source + 1, slot).has_value());
            if (const auto key = drop_tree_row(source, slot)) {
                received.push_back(*key);
            }
        };
        frames(frame, body, 2);
        const auto board = centre_of(frame, widget_kind::TREE_ROW, "Board");
        frame.set_mouse(board, false);
        frames(frame, body);
        frame.set_mouse(board, true);
        frames(frame, body);
        frame.set_mouse(slot.centre(), true);
        frames(frame, body, 2);
        CHECK(received.empty());
        frame.set_mouse(slot.centre(), false);
        frames(frame, body, 2);
        CHECK(received == std::vector<u64>{103});
    }

    TEST_CASE("regression - phase3b a keyed tree's drag_key is known as the view opens, before any row is drawn") {
        // The caller refuses the drop on the dragged row's descendants as it draws them (tree_row::drops NONE), so it
        // reads drag_key() before the rows: read only at the first step(), it was nullopt there and every descendant
        // took the drop, which entity.set_parent then refused with a WARN.
        kit_test::kit_test_frame frame;
        std::vector<tree_row> rows = mockup_rows();
        for (usize index = 0; index < rows.size(); ++index) {
            rows[index].key = 100 + index;
        }
        rows[0].draggable = false;
        std::optional<u64> beforeRows = std::nullopt;
        const std::function<void()> body = [&] {
            tree_view view("tree", {.rows = rows.size(), .size = math::vec2(262.0f, 300.0f), .dragDrop = true,
              .keyed = true});
            beforeRows = view.drag_key();
            while (view.step()) {
                for (usize index = view.first(); index < view.last(); ++index) {
                    view.row(index, rows[index]);
                }
            }
        };
        frames(frame, body, 2);
        CHECK_FALSE(beforeRows.has_value());
        const math::vec2 board = centre_of(frame, widget_kind::TREE_ROW, "Board");
        frame.set_mouse(board, false);
        frames(frame, body);
        frame.set_mouse(board, true);
        frames(frame, body);
        frame.set_mouse(board + math::vec2(0.0f, 12.0f), true);
        frames(frame, body, 2);
        REQUIRE(beforeRows.has_value());
        CHECK(*beforeRows == 103);
        frame.set_mouse(board + math::vec2(0.0f, 12.0f), false);
        frames(frame, body, 2);
        CHECK_FALSE(beforeRows.has_value());
    }
}

/*---------------------------------------------------------------------------*/
// Phase 4: the grid view, the tree's overlay scrollbar and its carried row

namespace {
    /// <summary>
    /// A grid over 'tiles' synthetic tiles (each named after NAMES, with an icon and a payload), its events of the last
    /// frame summed, and the tiles it drew.
    /// </summary>
    struct grid_fixture {
        grid_view_props props = {};
        std::vector<tree_select> selects = {};
        std::vector<usize> activates = {};
        std::vector<usize> contexts = {};
        std::vector<usize> dragStarts = {};
        std::optional<usize> reveal = std::nullopt;
        usize selected = NO_VIEW_ROW;
        usize drawn = 0;
        usize columns = 0;
        usize cursor = NO_VIEW_ROW;
        bool keyboard = false;
        bool disabled = false;

        void draw() {
            const disabled_scope off(disabled);
            grid_view grid("grid", props);
            if (reveal.has_value()) {
                grid.reveal(*reveal);
                reveal.reset();
            }
            drawn = 0;
            while (grid.step()) {
                for (usize index = grid.first(); index < grid.last(); ++index) {
                    grid.tile(index, {
                      .caption = NAMES[index % NAMES.size()],
                      .icon = index % 2 == 0 ? "entity.prefab" : "component.sprite",
                      .hint = "assets://tiles",
                      .payload = NAMES[index % NAMES.size()],
                      .selected = index == selected,
                      .dimmed = index == 3,
                    });
                    ++drawn;
                }
            }
            const grid_view_events &events = grid.events();
            if (events.select.has_value()) {
                selects.push_back(*events.select);
            }
            if (events.activate.has_value()) {
                activates.push_back(*events.activate);
            }
            if (events.context.has_value()) {
                contexts.push_back(*events.context);
            }
            if (events.dragStarted.has_value()) {
                dragStarts.push_back(*events.dragStarted);
            }
            columns = grid.columns();
            cursor = grid.cursor();
            keyboard = grid.has_keyboard();
        }
    };

    /// <summary>
    /// The recorded tile drawing 'index' (keyed "tile" under its index): the grid's tiles in the order drawn.
    /// </summary>
    [[nodiscard]] std::vector<record_item> tiles_of(kit_test::kit_test_frame &frame) {
        return items_of(frame, widget_kind::GRID_TILE);
    }
}

TEST_SUITE("editor/kit/views") {
    TEST_CASE("grid layout - 84 x 100 tiles at 100 %, the thumbnail and caption in them, GAP_ROW apart, columns") {
        const token_set tokens = make_token_set(kit_test::builtin("Midnight"));
        const fixed_text_metrics metrics;
        // CAPTION's line is 16: 4 + 72 + 4 + 16 + 4.
        CHECK(grid_tile_size(metrics, tokens) == math::vec2(84.0f, 100.0f));
        const grid_tile_parts parts = arrange_grid_tile(rect::at(math::vec2(10.0f, 20.0f), math::vec2(84.0f, 100.0f)),
          metrics, tokens);
        CHECK(parts.fill == rect::at(math::vec2(10.0f, 20.0f), math::vec2(84.0f, 100.0f)));
        CHECK(parts.thumbnail == rect::at(math::vec2(16.0f, 24.0f), math::vec2(72.0f, 72.0f)));
        CHECK(parts.caption == rect::at(math::vec2(14.0f, 100.0f), math::vec2(76.0f, 16.0f)));
        // n tiles take n x 84 + (n + 1) x 6: 6 fit 546, 5 below it; never fewer than one.
        CHECK(grid_columns(546.0f, metrics, tokens) == 6);
        CHECK(grid_columns(545.0f, metrics, tokens) == 5);
        CHECK(grid_columns(10.0f, metrics, tokens) == 1);
        CHECK(grid_columns(std::numeric_limits<f32>::quiet_NaN(), metrics, tokens) == 1);
        // Tile 7 of 3 columns: row 2, column 1.
        CHECK(grid_tile_rect(7, 3, math::vec2(0.0f), metrics, tokens) == rect::at(math::vec2(96.0f, 218.0f),
          math::vec2(84.0f, 100.0f)));
        CHECK(grid_tile_rect(7, 0, math::vec2(0.0f), metrics, tokens).min.y == 6.0f + 7.0f * 106.0f);
        // At 150 % every size scales.
        const token_set large = make_token_set(kit_test::builtin("Midnight"), 1.5f);
        const fixed_text_metrics largeMetrics(0.6f, 1.5f);
        CHECK(grid_tile_size(largeMetrics, large) == math::vec2(126.0f, 150.0f));
    }

    TEST_CASE("grid_view - only the rows the view shows are drawn, tiles in rows, the type icon without a thumbnail") {
        kit_test::kit_test_frame frame;
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        grid_fixture grid;
        grid.props.tiles = 10000;
        grid.props.size = math::vec2(560.0f, 400.0f);
        grid.selected = 1;
        const std::function<void()> body = [&] {
            grid.draw();
        };
        frames(frame, body, 2);
        // 560 less the 6 px scrollbar's room holds 6 columns; 400 px show four rows of 106 (the last cut).
        CHECK(grid.columns == 6);
        CHECK(grid.drawn == 24);
        const std::vector<record_item> tiles = tiles_of(frame);
        REQUIRE(tiles.size() == 24);
        CHECK(tiles[0].bounds == rect::at(math::vec2(6.0f, 6.0f), math::vec2(84.0f, 100.0f)));
        CHECK(tiles[1].bounds == rect::at(math::vec2(96.0f, 6.0f), math::vec2(84.0f, 100.0f)));
        CHECK(tiles[6].bounds.min.y == 112.0f);
        CHECK(frame.kit().record().key_of(tiles[0]) == "tile");
        CHECK(frame.kit().record().text_of(tiles[1]) == "Board");
        // The selected tile: the selected family's fill, its caption in accentText.
        CHECK(tiles[1].fill == colour_token::ACCENT_SOFT);
        CHECK(tiles[1].text == colour_token::ACCENT_TEXT);
        CHECK(tiles[0].fill == colour_token::CLEAR);
        CHECK(tiles[3].text == colour_token::DIMMED_TEXT);
        // The type icon in the thumbnail's well, muted (no thumbnail source): tile 5's sprite icon.
        const ImDrawList &list = *view_window(frame, "grid")->DrawList;
        const rect well = rect::at(math::vec2(6.0f + 5.0f * 90.0f + 6.0f, 6.0f + 4.0f), math::vec2(72.0f, 72.0f));
        CHECK(vertices_in(list, colour_of(frame, colour_token::MUTED), well) > 0);
        CHECK(vertices_in(list, colour_of(frame, colour_token::SUNKEN), well) > 0);
        // Steady frames allocate nothing, at any count of tiles.
        CONJURE_CHECK_NO_ALLOCATIONS((void) frame.frame(body));
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("grid layout - a banded grid's tiles are taller by the band, which lies between square and caption") {
        const token_set tokens = make_token_set(kit_test::builtin("Midnight"));
        const fixed_text_metrics metrics;
        CHECK(grid_tile_size(metrics, tokens, true) == math::vec2(84.0f, 104.0f));
        const rect tile = rect::at(math::vec2(10.0f, 20.0f), math::vec2(84.0f, 104.0f));
        const grid_tile_parts parts = arrange_grid_tile(tile, metrics, tokens, true);
        CHECK(parts.thumbnail == rect::at(math::vec2(16.0f, 24.0f), math::vec2(72.0f, 72.0f)));
        CHECK(parts.band == rect::at(math::vec2(16.0f, 96.0f), math::vec2(72.0f, 4.0f)));
        CHECK(parts.caption == rect::at(math::vec2(14.0f, 104.0f), math::vec2(76.0f, 16.0f)));
        CHECK(grid_tile_rect(3, 3, math::vec2(0.0f), metrics, tokens, true).min.y == 6.0f + 110.0f);
        // Without bands there is no strip.
        CHECK(arrange_grid_tile(tile, metrics, tokens).band == rect{});
    }

    TEST_CASE("grid_view - a banded tile shows its band under the square, a large strong icon and its corner mark") {
        kit_test::kit_test_frame frame;
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        const std::function<void()> body = [&] {
            grid_view grid("grid", {.tiles = 3, .size = math::vec2(300.0f, 200.0f), .bands = true});
            while (grid.step()) {
                for (usize index = grid.first(); index < grid.last(); ++index) {
                    // A scene, a folder (no band), and a texture whose file is gone.
                    constexpr std::array<std::string_view, 3> ICONS = {"tile.scene", "tile.folder", "tile.texture"};
                    constexpr std::array<colour_token, 3> BANDS = {
                        colour_token::BAND_SCENE, colour_token::CLEAR, colour_token::BAND_TEXTURE,
                    };
                    grid.tile(index, {
                      .caption = "tile",
                      .icon = ICONS[index],
                      .band = BANDS[index],
                      .mark = index == 2 ? "asset.problem" : "",
                      .dimmed = index == 2,
                    });
                }
            }
        };
        frames(frame, body, 2);
        const std::vector<record_item> tiles = tiles_of(frame);
        REQUIRE(tiles.size() == 3);
        const ImDrawList &list = *view_window(frame, "grid")->DrawList;
        const token_set &tokens = frame.kit().tokens();
        const auto parts_of = [&](usize index) {
            return arrange_grid_tile(tiles[index].bounds, metrics, tokens, true);
        };
        const auto drawn_in = [&](colour_token colour, const rect &area) {
            return vertices_in(list, colour_of(frame, colour), area);
        };
        // The band reaches the strip's bottom edge, in its type's colour, on its own tile alone.
        const rect scene = parts_of(0).band;
        CHECK(drawn_in(colour_token::BAND_SCENE, scene) > 0);
        const rect drawn = kit_test::vertex_bounds(list, colour_of(frame, colour_token::BAND_SCENE));
        // An anti-aliased edge's solid vertices lie half a pixel inside it.
        CHECK(drawn.max.y == doctest::Approx(scene.max.y - 0.5f));
        CHECK(drawn.min.x == doctest::Approx(scene.min.x + 0.5f));
        CHECK(drawn.max.x == doctest::Approx(scene.max.x - 0.5f));
        CHECK(drawn_in(colour_token::BAND_TEXTURE, parts_of(2).band) > 0);
        // A tile without a band: its square reaches down over the strip.
        CHECK(drawn_in(colour_token::SUNKEN, parts_of(1).band) > 0);
        CHECK(drawn_in(colour_token::SUNKEN, parts_of(0).band) == 0);
        // The icon is large and strong; a dimmed tile's is dimmed, and its mark stays in the warning colour.
        CHECK(drawn_in(colour_token::STRONG, parts_of(0).thumbnail) > 0);
        CHECK(drawn_in(colour_token::STRONG, parts_of(2).thumbnail) == 0);
        CHECK(drawn_in(colour_token::DIMMED_TEXT, parts_of(2).thumbnail) > 0);
        const rect square = parts_of(2).thumbnail;
        const math::vec2 middle = square.centre();
        const rect corner = rect{math::vec2(middle.x, square.min.y), math::vec2(square.max.x, middle.y)};
        const usize marks = kit_test::count_vertices(list, colour_of(frame, colour_token::WARNING));
        CHECK(marks > 0);
        CHECK(drawn_in(colour_token::WARNING, corner) == marks);
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("grid_view - a grid with notes has a second line, whose path loses its first folders where it is long") {
        const token_set plain = make_token_set(kit_test::builtin("Midnight"));
        const fixed_text_metrics metrics;
        CHECK(grid_tile_size(metrics, plain, true, true) == math::vec2(84.0f, 120.0f));
        const rect tile = rect::at(math::vec2(10.0f, 20.0f), math::vec2(84.0f, 120.0f));
        const grid_tile_parts parts = arrange_grid_tile(tile, metrics, plain, true, true);
        CHECK(parts.note == rect::at(math::vec2(14.0f, 120.0f), math::vec2(76.0f, 16.0f)));
        CHECK(arrange_grid_tile(tile, metrics, plain, true).note == rect{});
        CHECK(grid_tile_rect(3, 3, math::vec2(0.0f), metrics, plain, true, true).min.y == 6.0f + 126.0f);

        kit_test::kit_test_frame frame;
        frame.kit().set_metrics(&metrics);
        const std::function<void()> body = [&] {
            constexpr std::array<std::string_view, 4> NOTES = {
                "", "ui", "levels/forest/ui", "levels/a_folder_with_a_long_name",
            };
            grid_view grid("grid", {.tiles = 4, .size = math::vec2(400.0f, 200.0f), .bands = true, .notes = true});
            while (grid.step()) {
                for (usize index = grid.first(); index < grid.last(); ++index) {
                    grid.tile(index, {.caption = "cell", .note = NOTES[index], .icon = "tile.texture"});
                }
            }
        };
        frames(frame, body, 2);
        const std::vector<record_item> tiles = tiles_of(frame);
        REQUIRE(tiles.size() == 4);
        const auto text = [&](usize index) {
            return std::string(frame.kit().record().text_of(tiles[index]));
        };
        CHECK(text(0) == "cell");
        CHECK(text(1) == "cell ui");
        CHECK(text(2) == "cell \xE2\x80\xA6/forest/ui");
        CHECK(text(3) == "cell a_folder_with_a_long_name");
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("grid_view - toTop brings other tiles to their top and the keyboard starts over") {
        kit_test::kit_test_frame frame;
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        grid_fixture grid;
        grid.props.tiles = 1000;
        grid.props.size = math::vec2(560.0f, 400.0f);
        const std::function<void()> body = [&] {
            grid.draw();
        };
        frames(frame, body, 2);
        grid.reveal = 900;
        frames(frame, body, 3);
        REQUIRE(view_window(frame, "grid")->Scroll.y > 0.0f);
        REQUIRE(grid.cursor == 900);
        grid.props.toTop = true;
        frames(frame, body, 1);
        grid.props.toTop = false;
        frames(frame, body, 1);
        CHECK(view_window(frame, "grid")->Scroll.y == 0.0f);
        CHECK(grid.cursor == NO_VIEW_ROW);
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("grid_view - a click selects (Ctrl toggles, Shift a range), a double click activates, below clears") {
        kit_test::kit_test_frame frame;
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        grid_fixture grid;
        grid.props.tiles = 9;
        grid.props.size = math::vec2(560.0f, 400.0f);
        grid.props.multiSelect = true;
        const std::function<void()> body = [&] {
            grid.draw();
        };
        frames(frame, body, 2);
        const auto centre_of_tile = [&](usize index) {
            return tiles_of(frame)[index].bounds.centre();
        };
        click(frame, centre_of_tile(2), body);
        REQUIRE(grid.selects.size() == 1);
        CHECK(grid.selects[0] == tree_select{2, select_mode::REPLACE});
        CHECK(grid.cursor == 2);
        wait(frame, body);
        click_with(frame, centre_of_tile(4), ImGuiMod_Ctrl, body);
        CHECK(grid.selects.back() == tree_select{4, select_mode::TOGGLE});
        wait(frame, body);
        click_with(frame, centre_of_tile(7), ImGuiMod_Shift, body);
        CHECK(grid.selects.back() == tree_select{7, select_mode::RANGE});
        // A double click activates.
        wait(frame, body);
        click(frame, centre_of_tile(5), body);
        click(frame, centre_of_tile(5), body);
        CHECK(grid.activates == std::vector<usize>{5});
        // The right button asks for the tile's menu; below the tiles, for the view's.
        wait(frame, body);
        right_click(frame, centre_of_tile(0), body);
        right_click(frame, math::vec2(100.0f, 380.0f), body);
        CHECK(grid.contexts == std::vector<usize>{0, NO_VIEW_ROW});
        // A click below the tiles clears the selection.
        wait(frame, body);
        click(frame, math::vec2(100.0f, 380.0f), body);
        CHECK(grid.selects.back() == tree_select{NO_VIEW_ROW, select_mode::CLEAR});
        // Disabled: nothing.
        grid.selects.clear();
        grid.disabled = true;
        wait(frame, body);
        click(frame, centre_of_tile(1), body);
        CHECK(grid.selects.empty());
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("grid_view - the arrows move by a tile and a row, Home and End, pages, Shift a range, Enter activates") {
        kit_test::kit_test_frame frame;
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        enable_keyboard();
        grid_fixture grid;
        grid.props.tiles = 100;
        grid.props.size = math::vec2(560.0f, 400.0f);
        grid.props.multiSelect = true;
        const std::function<void()> body = [&] {
            grid.draw();
        };
        frames(frame, body, 2);
        click(frame, tiles_of(frame)[8].bounds.centre(), body);
        CHECK(grid.keyboard);
        grid.selects.clear();
        press(frame, ImGuiKey_RightArrow, body);
        CHECK(grid.cursor == 9);
        press(frame, ImGuiKey_LeftArrow, body);
        press(frame, ImGuiKey_LeftArrow, body);
        CHECK(grid.cursor == 7);
        press(frame, ImGuiKey_DownArrow, body);
        CHECK(grid.cursor == 13);
        press(frame, ImGuiKey_UpArrow, body);
        press(frame, ImGuiKey_UpArrow, body);
        CHECK(grid.cursor == 1);
        // From the first row Up stays.
        press(frame, ImGuiKey_UpArrow, body);
        CHECK(grid.cursor == 1);
        press(frame, ImGuiKey_End, body);
        CHECK(grid.cursor == 99);
        // From the last row (a short one) Down stays; Home goes to the first.
        press(frame, ImGuiKey_DownArrow, body);
        CHECK(grid.cursor == 99);
        press(frame, ImGuiKey_Home, body);
        CHECK(grid.cursor == 0);
        // A page: the rows the view shows less one (three of 106 in 400: two), times the columns.
        press(frame, ImGuiKey_PageDown, body);
        CHECK(grid.cursor == 12);
        press(frame, ImGuiKey_PageUp, body);
        CHECK(grid.cursor == 0);
        // The moves select the tile, with Shift a range; the keyboard's tile shows.
        CHECK(grid.selects.back() == tree_select{0, select_mode::REPLACE});
        press(frame, ImGuiKey_RightArrow, body, ImGuiMod_Shift);
        CHECK(grid.selects.back() == tree_select{1, select_mode::RANGE});
        press(frame, ImGuiKey_End, body);
        const ImGuiWindow *window = view_window(frame, "grid");
        CHECK(window->Scroll.y > 0.0f);
        press(frame, ImGuiKey_Enter, body);
        CHECK(grid.activates == std::vector<usize>{99});
        // A reveal scrolls to a tile and makes it the keyboard's.
        grid.reveal = 3;
        frames(frame, body, 2);
        CHECK(grid.cursor == 3);
        CHECK(window->Scroll.y == 0.0f);
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("regression - phase4a widgets-11 keypad Enter the frame after Enter still activates the grid's tile") {
        kit_test::kit_test_frame frame;
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        enable_keyboard();
        grid_fixture grid;
        grid.props.tiles = 20;
        grid.props.size = math::vec2(560.0f, 400.0f);
        const std::function<void()> body = [&] {
            grid.draw();
        };
        frames(frame, body, 2);
        click(frame, tiles_of(frame)[4].bounds.centre(), body);
        REQUIRE(grid.keyboard);
        grid.activates.clear();
        // Enter, then keypad Enter in the very next frame: both are the grid's (each key claimed every frame).
        kit_test::key(ImGuiKey_Enter, true);
        frames(frame, body);
        kit_test::key(ImGuiKey_Enter, false);
        kit_test::key(ImGuiKey_KeypadEnter, true);
        frames(frame, body);
        kit_test::key(ImGuiKey_KeypadEnter, false);
        frames(frame, body, 2);
        CHECK(grid.activates == std::vector<usize>{4, 4});
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("grid_view - Enter held activates once, and after a right click it is the clicked tile's") {
        kit_test::kit_test_frame frame;
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        enable_keyboard();
        grid_fixture grid;
        grid.props.tiles = 20;
        grid.props.size = math::vec2(560.0f, 400.0f);
        const std::function<void()> body = [&] {
            grid.draw();
        };
        frames(frame, body, 2);
        click(frame, tiles_of(frame)[4].bounds.centre(), body);
        REQUIRE(grid.keyboard);
        grid.activates.clear();
        // Two seconds and more of frames: an arrow held as long moves on, Enter opens once.
        const ImGuiIO &io = ImGui::GetIO();
        const int held = static_cast<int>(2.0f / io.DeltaTime);
        for (const ImGuiKey key : {ImGuiKey_Enter, ImGuiKey_KeypadEnter}) {
            kit_test::key(key, true);
            frames(frame, body, held);
            kit_test::key(key, false);
            frames(frame, body, 2);
        }
        CHECK(grid.activates == std::vector<usize>{4, 4});
        kit_test::key(ImGuiKey_RightArrow, true);
        frames(frame, body, held);
        kit_test::key(ImGuiKey_RightArrow, false);
        frames(frame, body, 2);
        CHECK(grid.cursor > 6);

        click(frame, tiles_of(frame)[4].bounds.centre(), body);
        grid.activates.clear();
        grid.contexts.clear();
        const math::vec2 other = tiles_of(frame)[9].bounds.centre();
        ImGui::GetIO().AddMousePosEvent(other.x, other.y);
        frames(frame, body);
        ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Right, true);
        frames(frame, body);
        ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Right, false);
        frames(frame, body, 2);
        REQUIRE(grid.contexts == std::vector<usize>{9});
        CHECK(grid.cursor == 9);
        press(frame, ImGuiKey_Enter, body);
        CHECK(grid.activates == std::vector<usize>{9});
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("grid_view - a tile with a payload drags out carrying it, at rest while carried, none without one") {
        kit_test::kit_test_frame frame;
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        grid_fixture grid;
        grid.props.tiles = 9;
        grid.props.size = math::vec2(560.0f, 400.0f);
        grid.props.dragSource = true;
        std::optional<std::string> carried = std::nullopt;
        const std::function<void()> body = [&] {
            grid.draw();
            const std::optional<std::string_view> payload = dragged_tile();
            carried = payload.has_value() ? std::optional<std::string>(std::string(*payload)) : std::nullopt;
        };
        frames(frame, body, 2);
        const math::vec2 from = tiles_of(frame)[1].bounds.centre();
        frame.set_mouse(from, false);
        frames(frame, body);
        frame.set_mouse(from, true);
        frames(frame, body);
        CHECK_FALSE(carried.has_value());
        frame.set_mouse(from + math::vec2(40.0f, 20.0f), true);
        frames(frame, body);
        CHECK(grid.dragStarts == std::vector<usize>{1});
        frame.set_mouse(from + math::vec2(200.0f, 200.0f), true);
        frames(frame, body, 2);
        REQUIRE(carried.has_value());
        CHECK(*carried == "Board");
        CHECK(grid.dragStarts == std::vector<usize>{1});
        // The carried tile is drawn at rest, never held: no dark band for the whole drag.
        CHECK(tiles_of(frame)[1].fill == colour_token::CLEAR);
        // The kit's tooltip names it at the pointer.
        bool named = false;
        for (const record_item &item : frame.kit().record().items()) {
            named = named || (item.kind == widget_kind::LABEL && frame.kit().record().text_of(item) == "Board");
        }
        CHECK(named);
        // Let go, ImGui ends the drag once its source stopped refreshing the payload (two frames on).
        frame.set_mouse(from + math::vec2(200.0f, 200.0f), false);
        frames(frame, body, 3);
        CHECK_FALSE(carried.has_value());
        // Without dragSource nothing drags.
        grid.props.dragSource = false;
        grid.dragStarts.clear();
        frame.set_mouse(from, false);
        frames(frame, body);
        frame.set_mouse(from, true);
        frames(frame, body);
        frame.set_mouse(from + math::vec2(40.0f, 20.0f), true);
        frames(frame, body, 2);
        CHECK(grid.dragStarts.empty());
        CHECK_FALSE(carried.has_value());
        frame.set_mouse(from, false);
        frames(frame, body);
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("tree_view - its scrollbar lies over the rows: the grab painted over them, dragged it scrolls") {
        kit_test::kit_test_frame frame;
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        tree_fixture tree;
        tree.count = 200;
        tree.props.size = math::vec2(262.0f, 220.0f);
        const std::function<void()> body = [&] {
            tree.draw();
        };
        frames(frame, body, 3);
        const std::vector<record_item> rows = items_of(frame, widget_kind::TREE_ROW);
        REQUIRE_FALSE(rows.empty());
        // The rows keep the whole width (fills 4 to 258), no gutter.
        CHECK(rows[0].bounds.max.x == 262.0f);
        const ImGuiWindow *window = view_window(frame, "tree");
        CHECK_FALSE(window->ScrollbarY);
        // The grab, shown while the pointer is over the rows (hidden at rest, phase 5): the scrollbar grab's colour
        // over the whole strip, 256 to 262 (its middle 2 px before), over the rows, the last vertices of the window's
        // list.
        frame.set_mouse(math::vec2(100.0f, 50.0f), false);
        frames(frame, body, 2);
        const ImDrawList &list = *window->DrawList;
        const theme_colour grab = colour_of(frame, colour_token::CONTROL_LINE);
        const std::optional<rect> painted = bounds_in(list, grab, rect{math::vec2(255.0f, 0.0f),
          math::vec2(263.0f, 220.0f)});
        REQUIRE(painted.has_value());
        // The rounded fill spans 256 to 262. Its 1 px anti-aliasing fringe straddles each edge, so bounds_in
        // finds the fully coloured vertices half a pixel inside. Allow only the normal's reciprocal-root rounding.
        constexpr f32 EDGE = kit_test::EDGE_ROUNDING;
        CHECK(painted->min.x >= 256.5f - EDGE);
        CHECK(painted->min.x <= 256.5f + EDGE);
        CHECK(painted->max.x <= 261.5f + EDGE);
        CHECK(painted->max.x >= 261.5f - EDGE);
        CHECK(painted->min.y >= 0.0f);
        // Over the rows: its vertices come after every row's icon.
        const ImU32 ink = packed(colour_of(frame, colour_token::BODY_TEXT));
        int lastRow = -1;
        int firstGrab = list.VtxBuffer.Size;
        for (int index = 0; index < list.VtxBuffer.Size; ++index) {
            const ImDrawVert &vertex = list.VtxBuffer[index];
            if (vertex.col == ink) {
                lastRow = index;
            } else if (vertex.col == packed(grab) && vertex.pos.x >= 257.0f) {
                firstGrab = std::min(firstGrab, index);
            }
        }
        CHECK(lastRow >= 0);
        CHECK(firstGrab > lastRow);
        // Dragged down, it scrolls; the wheel scrolls too.
        frame.set_mouse(math::vec2(259.0f, 10.0f), false);
        frames(frame, body, 2);
        frame.set_mouse(math::vec2(259.0f, 10.0f), true);
        frames(frame, body);
        frame.set_mouse(math::vec2(259.0f, 120.0f), true);
        frames(frame, body, 2);
        frame.set_mouse(math::vec2(259.0f, 120.0f), false);
        frames(frame, body);
        CHECK(window->Scroll.y > 0.0f);
        // A row under the bar is not hovered there: the bar takes the pointer.
        frame.set_mouse(math::vec2(259.0f, 50.0f), false);
        frames(frame, body, 2);
        CHECK(ImGui::GetCurrentContext()->HoveredId == ImGui::GetWindowScrollbarID(view_window(frame, "tree"),
          ImGuiAxis_Y));
        // Without enough rows to scroll there is no bar and no grab.
        tree.count = 3;
        frames(frame, body, 3);
        CHECK_FALSE(bounds_in(*view_window(frame, "tree")->DrawList, grab, rect{math::vec2(255.0f, 0.0f),
          math::vec2(263.0f, 220.0f)}).has_value());
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("regression - phase4a widgets-5 and 6 the overlay scrollbar moves the rows in its frame, the wheel too") {
        kit_test::kit_test_frame frame;
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        tree_fixture tree;
        tree.count = 200;
        tree.props.size = math::vec2(262.0f, 220.0f);
        const std::function<void()> body = [&] {
            tree.draw();
        };
        frames(frame, body, 3);
        // Every row lies a whole number of rows below where the window's scroll of this frame puts the first one.
        const auto rows_follow_scroll = [&] {
            const ImGuiWindow *window = view_window(frame, "tree");
            const f32 top = window->Pos.y - window->Scroll.y;
            bool aligned = true;
            usize seen = 0;
            for (const record_item &item : items_of(frame, widget_kind::TREE_ROW)) {
                const f32 rows = (item.bounds.min.y - top) / 22.0f;
                aligned = aligned && std::abs(rows - std::round(rows)) < 0.01f;
                ++seen;
            }
            return aligned && seen > 0;
        };
        CHECK(rows_follow_scroll());
        // The bar dragged down 7 px a frame: in each frame of the drag the rows lie at that frame's scroll.
        frame.set_mouse(math::vec2(259.0f, 10.0f), false);
        frames(frame, body, 2);
        frame.set_mouse(math::vec2(259.0f, 10.0f), true);
        frames(frame, body);
        f32 scrolled = 0.0f;
        usize moves = 0;
        for (f32 y = 17.0f; y <= 80.0f; y += 7.0f) {
            frame.set_mouse(math::vec2(259.0f, y), true);
            frames(frame, body);
            const f32 now = view_window(frame, "tree")->Scroll.y;
            moves += now != scrolled ? 1 : 0;
            scrolled = now;
            CAPTURE(y);
            CHECK(rows_follow_scroll());
        }
        CHECK(moves > 3);
        frame.set_mouse(math::vec2(259.0f, 80.0f), false);
        frames(frame, body, 2);
        // The wheel over the rows (away from the bar) scrolls the tree, which draws ImGui no scrollbar.
        const f32 before = view_window(frame, "tree")->Scroll.y;
        REQUIRE(before > 0.0f);
        frame.set_mouse(math::vec2(100.0f, 100.0f), false);
        frames(frame, body, 2);
        ImGui::GetIO().AddMouseWheelEvent(0.0f, 1.0f);
        frames(frame, body, 2);
        CHECK(view_window(frame, "tree")->Scroll.y < before);
        ImGui::GetIO().AddMouseWheelEvent(0.0f, -2.0f);
        frames(frame, body, 2);
        CHECK(view_window(frame, "tree")->Scroll.y > before);
        CHECK(rows_follow_scroll());
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("tree_view - the dragged row keeps its look at rest while carried, never the held fill") {
        kit_test::kit_test_frame frame;
        tree_fixture tree;
        tree.rows = mockup_rows();
        tree.props.dragDrop = true;
        tree.props.size = math::vec2(262.0f, 400.0f);
        const std::function<void()> body = [&] {
            tree.draw();
        };
        frames(frame, body, 2);
        const rect camera = item_with(frame, widget_kind::TREE_ROW, "Camera")->bounds;
        frame.set_mouse(camera.centre(), false);
        frames(frame, body);
        frame.set_mouse(camera.centre(), true);
        frames(frame, body);
        // Pressed, before the drag starts: the held fill.
        CHECK(item_with(frame, widget_kind::TREE_ROW, "Camera")->fill == colour_token::GHOST_HELD);
        frame.set_mouse(camera.centre() + math::vec2(0.0f, 60.0f), true);
        frames(frame, body, 2);
        REQUIRE(tree.dragSource.has_value());
        CHECK(item_with(frame, widget_kind::TREE_ROW, "Camera")->fill == colour_token::CLEAR);
        frame.set_mouse(math::vec2(150.0f, 395.0f), false);
        frames(frame, body);
        wait(frame, body);
    }
}

// Phase 4b: a grid whose tiles fill it, a drag's opaque chip

TEST_SUITE("editor/kit/views") {
    TEST_CASE("regression - phase4b images-6 a grid whose tiles fill its view does not scroll by a blank tile row") {
        // The area below the rows was at least one row tall, a whole 106 px tile row: 9 tiles in 2 rows of a 212 px
        // view scrolled by it into emptiness. Two rows and their three gaps (one above each, one below the last) take
        // 218 px: in 218 nothing scrolls, in 212 the last gap's 6 px do, never a row.
        kit_test::kit_test_frame frame;
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        grid_fixture grid;
        grid.props.tiles = 9;
        grid.props.size = math::vec2(560.0f, 218.0f);
        const std::function<void()> body = [&] {
            grid.draw();
        };
        frames(frame, body, 3);
        REQUIRE(grid.columns == 6);
        const ImGuiWindow *window = view_window(frame, "grid");
        CHECK(window->ScrollMax.y == 0.0f);
        CHECK_FALSE(window->ScrollbarY);
        grid.props.size = math::vec2(560.0f, 212.0f);
        frames(frame, body, 3);
        CHECK(view_window(frame, "grid")->ScrollMax.y == 6.0f);
        // Where the tiles leave room, a click below them still clears the selection.
        grid.props.size = math::vec2(560.0f, 300.0f);
        frames(frame, body, 2);
        CHECK(view_window(frame, "grid")->ScrollMax.y == 0.0f);
        click(frame, math::vec2(100.0f, 280.0f), body);
        REQUIRE_FALSE(grid.selects.empty());
        CHECK(grid.selects.back() == tree_select{NO_VIEW_ROW, select_mode::CLEAR});
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("regression - phase5 images M grid tile rows are spaced evenly, a gap above each and below the last") {
        // The v11 images: the tile rows had 6 px above them and 0 below, the last row on the view's bottom edge.
        kit_test::kit_test_frame frame;
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        grid_fixture grid;
        grid.props.tiles = 9;
        grid.props.size = math::vec2(560.0f, 160.0f);
        const std::function<void()> body = [&] {
            grid.draw();
        };
        frames(frame, body, 3);
        REQUIRE(grid.columns == 6);
        // Scrolled to the end, the last row lies a gap above the view's bottom, as the first lies a gap below its top.
        ImGuiWindow *window = view_window(frame, "grid");
        REQUIRE(window->ScrollMax.y > 0.0f);
        ImGui::SetScrollY(window, window->ScrollMax.y);
        frames(frame, body, 2);
        f32 lowest = -1.0f;
        for (const record_item &tile : items_of(frame, widget_kind::GRID_TILE)) {
            lowest = std::max(lowest, tile.bounds.max.y);
        }
        const f32 bottom = view_window(frame, "grid")->InnerRect.Max.y;
        CHECK(bottom - lowest == doctest::Approx(6.0f));
        ImGui::SetScrollY(view_window(frame, "grid"), 0.0f);
        frames(frame, body, 2);
        f32 highest = 1.0e9f;
        for (const record_item &tile : items_of(frame, widget_kind::GRID_TILE)) {
            highest = std::min(highest, tile.bounds.min.y);
        }
        CHECK(highest - view_window(frame, "grid")->InnerRect.Min.y == doctest::Approx(6.0f));
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("regression - phase4b images-7 a drag's chip is opaque, so it reads over any row it is carried across") {
        // ImGui draws a drag and drop tooltip at 60 % of its fill's opacity: the chip read two-toned over a selected
        // row (Midnight's #28354e on it, #21242a off it).
        kit_test::kit_test_frame frame;
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        grid_fixture grid;
        grid.props.tiles = 9;
        grid.props.size = math::vec2(560.0f, 400.0f);
        grid.props.dragSource = true;
        const std::function<void()> body = [&] {
            grid.draw();
        };
        frames(frame, body, 2);
        const math::vec2 from = tiles_of(frame)[1].bounds.centre();
        frame.set_mouse(from, false);
        frames(frame, body);
        frame.set_mouse(from, true);
        frames(frame, body);
        frame.set_mouse(from + math::vec2(200.0f, 200.0f), true);
        frames(frame, body, 3);
        REQUIRE(dragged_tile().has_value());
        const ImGuiWindow *chip = nullptr;
        for (const ImGuiWindow *window : ImGui::GetCurrentContext()->Windows) {
            const std::string_view name = window->Name;
            if (name.starts_with("##Tooltip_DragDrop") && window->Active) {
                chip = window;
            }
        }
        REQUIRE(chip != nullptr);
        // Its fill: the popup surface, opaque, across the whole chip.
        const theme_colour popup = frame.kit().tokens().colour(colour_token::POPUP);
        REQUIRE(popup.a == 255);
        const rect fill = kit_test::vertex_bounds(*chip->DrawList, popup);
        REQUIRE_FALSE(fill.empty());
        const rect window = rect::at(math::vec2(chip->Pos.x, chip->Pos.y), math::vec2(chip->Size.x, chip->Size.y));
        CHECK(kit_test::near(fill, window, 1.5f));
        frame.set_mouse(from + math::vec2(200.0f, 200.0f), false);
        frames(frame, body, 3);
        frame.kit().set_metrics(nullptr);
    }
}

// The final checkpoint (the v12 images, item 1): the list, table and grid views scroll under the overlay scrollbar

namespace {
    /// <summary>
    /// How many vertices of a window's draw list lie strictly inside 'area' across (and within it down) in the colour
    /// of a scrollbar grab, any of its three states at any opacity: the overlay scrollbar's grab.
    /// </summary>
    [[nodiscard]] usize grab_vertices_in(const ImGuiWindow &window, const rect &area) {
        constexpr std::array<ImGuiCol, 3> GRAB_COLOURS = {
            ImGuiCol_ScrollbarGrab, ImGuiCol_ScrollbarGrabHovered, ImGuiCol_ScrollbarGrabActive,
        };
        usize count = 0;
        for (const ImGuiCol colour : GRAB_COLOURS) {
            const ImU32 rgb = ImGui::GetColorU32(colour) & ~IM_COL32_A_MASK;
            for (const ImDrawVert &vertex : window.DrawList->VtxBuffer) {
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
    /// Holds a view's scrollbar to the tree's (3.16.12): ImGui draws none and reserves no gutter, so the view's rows
    /// keep its whole width ('width', the view lying at x 0); the kit's strip is the style's scrollbar wide at the
    /// view's right edge, hidden at rest, takes the pointer over every column of it (where ImGui's own took it only in
    /// its middle 2 px) with the grab showing, and dragged down it scrolls the view.
    /// </summary>
    void check_overlay_scrollbar(
      kit_test::kit_test_frame &frame,
      const std::function<void()> &body,
      std::string_view key,
      f32 width
    ) {
        CAPTURE(key);
        frames(frame, body, 3);
        ImGuiWindow *window = view_window(frame, key);
        REQUIRE(window->ScrollMax.y > 0.0f);
        CHECK_FALSE(window->ScrollbarY);
        CHECK(window->WorkRect.Max.x == doctest::Approx(width));
        const rect bar = detail::overlay_scrollbar_frame(*window);
        REQUIRE_FALSE(bar.empty());
        CHECK(bar.width() == doctest::Approx(ImGui::GetStyle().ScrollbarSize));
        CHECK(bar.max.x == doctest::Approx(width));
        // At rest, the pointer elsewhere long enough for the bar to linger and fade: no grab.
        frame.set_mouse(math::vec2(width + 100.0f, 10.0f), false);
        const f64 rest = detail::OVERLAY_SCROLLBAR_LINGER + detail::OVERLAY_SCROLLBAR_FADE;
        frames(frame, body, static_cast<i32>(std::ceil(rest * 60.0)) + 2);
        CHECK(detail::overlay_scrollbar_opacity(*window) == 0.0f);
        CHECK(grab_vertices_in(*window, bar) == 0);
        // Every column of the strip takes the pointer, its edges included, and the grab shows under it.
        const ImGuiID id = ImGui::GetWindowScrollbarID(window, ImGuiAxis_Y);
        for (const f32 x : {bar.min.x + 0.5f, bar.centre().x, bar.max.x - 0.5f}) {
            CAPTURE(x);
            frame.set_mouse(math::vec2(x, bar.min.y + 4.0f), false);
            frames(frame, body, 3);
            CHECK(ImGui::GetCurrentContext()->HoveredId == id);
            CHECK(grab_vertices_in(*window, bar) > 0);
        }
        // Pressed at its left column and dragged down, it scrolls the rows.
        const math::vec2 at(bar.min.x + 0.5f, bar.min.y + 4.0f);
        frame.set_mouse(at, true);
        frames(frame, body, 2);
        frame.set_mouse(at + math::vec2(0.0f, 60.0f), true);
        frames(frame, body, 3);
        frame.set_mouse(at + math::vec2(0.0f, 60.0f), false);
        frames(frame, body, 2);
        CHECK(view_window(frame, key)->Scroll.y > 0.0f);
    }
}

TEST_SUITE("editor/kit/views") {
    TEST_CASE("regression - phase5 images v12-1 list, table and grid views scroll under the grabbable overlay bar") {
        // The v12 images: list_view, table_view and grid_view kept ImGui's own scrollbar, which takes the pointer only
        // in the middle 2 px of its 6 px strip; at a panel's edge those lie inside a dock splitter's or a floating
        // border's hover padding, so the History list, the Console log and the Persist table could not be grabbed
        // there (0 of 6 columns scrolled), and their 2 px thumbs showed at rest. They take the tree's overlay
        // scrollbar now.
        kit_test::kit_test_frame frame(TABLE_DISPLAY);
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        constexpr f32 WIDTH = 262.0f;

        // A log: its lines span the view.
        list_fixture log;
        log.props.look = list_look::LOG;
        log.props.size = math::vec2(WIDTH, 200.0f);
        log.lines.assign(200, log_line{"12:00:00.000", "game", "tick", core::log_level::INFO});
        const std::function<void()> drawLog = [&] {
            log.draw();
        };
        check_overlay_scrollbar(frame, drawLog, "log", WIDTH);
        const std::vector<record_item> lines = items_of(frame, widget_kind::LOG_ROW);
        REQUIRE_FALSE(lines.empty());
        CHECK(lines.front().bounds.max.x == doctest::Approx(WIDTH));

        // History entries: rows across the view, their fills 4 in from its sides.
        list_fixture history;
        history.props.look = list_look::HISTORY;
        history.props.size = math::vec2(WIDTH, 200.0f);
        history.entries.assign(200, history_entry{.label = "Set 1 value", .detail = "Editor"});
        const std::function<void()> drawHistory = [&] {
            history.draw();
        };
        check_overlay_scrollbar(frame, drawHistory, "history", WIDTH);
        const std::vector<record_item> entries = items_of(frame, widget_kind::HISTORY_ROW);
        REQUIRE_FALSE(entries.empty());
        CHECK(entries.front().bounds.max.x == doctest::Approx(WIDTH));

        // A table: its rows, and so its columns, keep the table's width whether the rows scroll or not.
        table_fixture table;
        table.synthetic = 200;
        table.props.size = math::vec2(WIDTH, 224.0f);
        const std::function<void()> drawTable = [&] {
            table.draw();
        };
        check_overlay_scrollbar(frame, drawTable, "pins", WIDTH);
        const std::vector<record_item> rows = items_of(frame, widget_kind::TABLE_ROW);
        REQUIRE_FALSE(rows.empty());
        CHECK(rows.front().bounds.max.x == doctest::Approx(WIDTH));

        // A grid: its columns leave the bar's room, so no tile lies under the bar.
        grid_fixture grid;
        grid.props.tiles = 60;
        grid.props.size = math::vec2(WIDTH, 200.0f);
        const std::function<void()> drawGrid = [&] {
            grid.draw();
        };
        check_overlay_scrollbar(frame, drawGrid, "grid", WIDTH);
        const rect gridBar = detail::overlay_scrollbar_frame(*view_window(frame, "grid"));
        const std::vector<record_item> tiles = items_of(frame, widget_kind::GRID_TILE);
        REQUIRE_FALSE(tiles.empty());
        for (const record_item &tile : tiles) {
            CHECK(tile.bounds.max.x <= gridBar.min.x);
        }
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("regression - prelanding kit-1 a following log that keeps growing keeps its overlay bar hidden at rest") {
        // The review: list_view's follow scrolled the view to each new line, and the overlay scrollbar counted that
        // scroll as use, so the Console with Auto-scroll on showed its thumb for as long as lines kept coming. The
        // scroll a view makes to follow its rows is its own; one made anywhere else (a reveal, the user's) still shows
        // the bar.
        kit_test::kit_test_frame frame;
        list_fixture log;
        log.props.look = list_look::LOG;
        log.props.follow = true;
        log.props.size = math::vec2(400.0f, 190.0f);
        log.lines.assign(40, log_line{"12:00:00.000", "game", "tick", core::log_level::INFO});
        const std::function<void()> body = [&] {
            log.draw();
        };
        frame.set_mouse(math::vec2(600.0f, 500.0f), false);
        frames(frame, body, 3);
        // A line every frame for longer than the bar lingers and fades, the pointer away.
        const f64 rest = detail::OVERLAY_SCROLLBAR_LINGER + detail::OVERLAY_SCROLLBAR_FADE;
        for (i32 index = 0; index < static_cast<i32>(std::ceil(rest * 60.0)) + 30; ++index) {
            log.lines.push_back(log_line{"12:00:01.000", "game", "tock", core::log_level::INFO});
            frames(frame, body);
        }
        ImGuiWindow *window = view_window(frame, "log");
        // It followed every line, and its bar rests.
        CHECK(window->Scroll.y == doctest::Approx(window->ScrollMax.y));
        CHECK(window->Scroll.y > 0.0f);
        CHECK(detail::overlay_scrollbar_opacity(*window) == 0.0f);
        CHECK(grab_vertices_in(*window, detail::overlay_scrollbar_frame(*window)) == 0);
        // A scroll the view did not make to follow its rows (to its top, as a reveal does) shows the bar.
        ImGui::SetScrollY(window, 0.0f);
        frames(frame, body, 2);
        window = view_window(frame, "log");
        CHECK(window->Scroll.y == 0.0f);
        CHECK(detail::overlay_scrollbar_opacity(*window) == 1.0f);
        CHECK(grab_vertices_in(*window, detail::overlay_scrollbar_frame(*window)) > 0);
    }
}

// C1 round 4, the owner's divider look (#327). His words on the C1-D pictures: "Those dividers appear broken as though
// moving one does not affect the whole. It must be one single line as it moves **everything** together." So a table's
// divider is one unbroken line from the header's top through every row, selected ones included, and a log's through
// every line shown, and a drag from any row moves the column. His round 5 words changed the colours these tests
// expected (faint under the pointer, accent while dragged): "Keep the line using the dark accent colour, I don't like
// the changing hovered or clicked." So the line is line2 at rest, under the pointer and while dragged; the resize
// pointer shows it can be dragged.

namespace {
    constexpr std::array<f32, 2> DIVIDER_SCALES = {1.0f, 1.5f};

    /// <summary>
    /// The dividers' strips down a table's rows (SEPARATOR items keyed "resize.rows"), in submission order.
    /// </summary>
    [[nodiscard]] std::vector<record_item> rows_strips(kit_test::kit_test_frame &frame) {
        std::vector<record_item> found = {};
        for (const record_item &item : frame.kit().record().items()) {
            if (item.kind == widget_kind::SEPARATOR && frame.kit().record().key_of(item) == "resize.rows") {
                found.push_back(item);
            }
        }
        return found;
    }

    /// <summary>
    /// The runs of 'token' a draw list holds down a grip's gap.
    /// </summary>
    [[nodiscard]] std::vector<rect> runs_in_gap(
      kit_test::kit_test_frame &frame,
      const ImDrawList &list,
      colour_token token,
      const rect &grip
    ) {
        return editor_test::drawn_runs(list, colour_of(frame, token), grip.min.x, grip.max.x);
    }

    /// <summary>
    /// The Persist pins table at 'scale', 946 px wide at 100 %, selectable, its row 1 selected.
    /// </summary>
    [[nodiscard]] table_fixture divider_table(f32 scale) {
        table_fixture table;
        table.props.size = math::vec2(946.0f * scale, 300.0f);
        table.props.selectable = true;
        table.selected = 1;
        return table;
    }

    /// <summary>
    /// Checks that a table's rows' window drew each of its two dividers as one unbroken run of 'token', from the
    /// header's top to the last row's bottom, LINE_WIDTH wide, and none of the other states' colours there.
    /// </summary>
    void check_table_lines(kit_test::kit_test_frame &frame, colour_token token, usize lit = 2) {
        const ImDrawList &rows = *view_window(frame, "pins")->DrawList;
        const std::vector<record_item> grips = all_grips(frame);
        const std::vector<record_item> tableRows = items_of(frame, widget_kind::TABLE_ROW);
        REQUIRE(grips.size() == 2);
        REQUIRE(tableRows.size() == 4);
        for (usize index = 0; index < grips.size(); ++index) {
            CAPTURE(index);
            const colour_token expected = index == lit || lit >= grips.size() ? token : colour_token::LINE2;
            const std::vector<rect> runs = runs_in_gap(frame, rows, expected, grips[index].bounds);
            REQUIRE(runs.size() == 1);
            CHECK(runs.front().min.y == grips[index].bounds.min.y);
            CHECK(runs.front().max.y == tableRows.back().bounds.max.y);
            CHECK(runs.front().width() == frame.kit().tokens().px(metric::LINE_WIDTH));
            for (const colour_token other : {colour_token::LINE2, colour_token::FAINT, colour_token::ACCENT}) {
                if (other != expected) {
                    CHECK(runs_in_gap(frame, rows, other, grips[index].bounds).empty());
                }
            }
        }
    }
}

TEST_SUITE("editor/kit/views") {
    TEST_CASE("table_view - each divider is one unbroken line from the header's top through every row") {
        for (const f32 scale : DIVIDER_SCALES) {
            CAPTURE(scale);
            kit_test::kit_test_frame frame(WIDE_DISPLAY);
            frame.kit().apply_theme(kit_test::builtin("Midnight"), scale);
            table_fixture table = divider_table(scale);
            const std::function<void()> body = [&] {
                table.draw();
            };
            frames(frame, body, 2);
            // At rest: one line2 line per divider down the rows' window, over the selected row's accentSoft fill
            // (drawn after it), and no second piece in the header's window.
            check_table_lines(frame, colour_token::LINE2);
            const ImDrawList &rows = *view_window(frame, "pins")->DrawList;
            const ImU32 selected = packed(colour_of(frame, colour_token::ACCENT_SOFT));
            const ImU32 line2 = packed(colour_of(frame, colour_token::LINE2));
            const std::vector<record_item> grips = all_grips(frame);
            int lastFill = -1;
            int firstLine = rows.VtxBuffer.Size;
            for (int index = 0; index < rows.VtxBuffer.Size; ++index) {
                const ImDrawVert &vertex = rows.VtxBuffer[index];
                if (vertex.col == selected) {
                    lastFill = index;
                }
                const bool inGap = vertex.pos.x >= grips[0].bounds.min.x && vertex.pos.x <= grips[0].bounds.max.x;
                if (vertex.col == line2 && inGap) {
                    firstLine = std::min(firstLine, index);
                }
            }
            REQUIRE(lastFill >= 0);
            CHECK(firstLine > lastFill);
            const ImGuiWindow *kitWindow = ImGui::FindWindowByName("Kit");
            REQUIRE(kitWindow != nullptr);
            for (const record_item &grip : grips) {
                CHECK(runs_in_gap(frame, *kitWindow->DrawList, colour_token::LINE2, grip.bounds).empty());
            }
        }
    }

    TEST_CASE("table_view - the pointer over the header's or any row's part of a divider shows the resize pointer, "
      "the line stays line2") {
        for (const f32 scale : DIVIDER_SCALES) {
            CAPTURE(scale);
            kit_test::kit_test_frame frame(WIDE_DISPLAY);
            frame.kit().apply_theme(kit_test::builtin("Midnight"), scale);
            table_fixture table = divider_table(scale);
            const std::function<void()> body = [&] {
                table.draw();
            };
            frames(frame, body, 2);
            const std::vector<record_item> grips = all_grips(frame);
            const std::vector<record_item> rows = items_of(frame, widget_kind::TABLE_ROW);
            REQUIRE(rows.size() == 4);
            for (usize grip = 0; grip < grips.size(); ++grip) {
                const std::array<std::optional<usize>, 3> under = {std::nullopt, usize{1}, usize{3}};
                usize place = 0;
                const f32 x = grips[grip].bounds.centre().x;
                const std::array<std::pair<std::string_view, f32>, 3> places = {
                    std::pair{std::string_view("header"), grips[grip].bounds.centre().y},
                    std::pair{std::string_view("selected row"), rows[1].bounds.centre().y},
                    std::pair{std::string_view("last row"), rows[3].bounds.centre().y},
                };
                for (const auto &[name, y] : places) {
                    CAPTURE(grip);
                    CAPTURE(name);
                    frame.set_mouse(math::vec2(x, y), false);
                    frames(frame, body, 2);
                    CHECK(ImGui::GetMouseCursor() == ImGuiMouseCursor_ResizeEW);
                    check_table_lines(frame, colour_token::LINE2);
                    CHECK(all_grips(frame)[grip].line == colour_token::LINE2);
                    const std::vector<record_item> strips = rows_strips(frame);
                    REQUIRE(strips.size() == 2);
                    CHECK(strips[grip].line == colour_token::LINE2);
                    CHECK(strips[1 - grip].line == colour_token::LINE2);
                    // Hovered all the same: the header's grip or the strip down the rows, whichever is under it.
                    CHECK((all_grips(frame)[grip].has(item_state_flags::HOVERED) ||
                      strips[grip].has(item_state_flags::HOVERED)));
                    // The rows keep their own look. The strip takes only the left button: the row under the pointer
                    // is hovered for its tooltip and right-click menu (management's check of the dividers commit),
                    // no other row is, and none takes its hovered fill.
                    const std::vector<record_item> now = items_of(frame, widget_kind::TABLE_ROW);
                    REQUIRE(now.size() == rows.size());
                    for (usize row = 0; row < now.size(); ++row) {
                        CAPTURE(row);
                        CHECK(now[row].has(item_state_flags::HOVERED) == (under[place] == row));
                        CHECK(now[row].fill == rows[row].fill);
                    }
                    ++place;
                }
            }
        }
    }

    TEST_CASE("table_view - a drag from any row's part of a divider moves the column, the line stays line2") {
        for (const f32 scale : DIVIDER_SCALES) {
            CAPTURE(scale);
            kit_test::kit_test_frame frame(WIDE_DISPLAY);
            frame.kit().apply_theme(kit_test::builtin("Midnight"), scale);
            table_fixture table = divider_table(scale);
            const std::function<void()> body = [&] {
                table.draw();
            };
            frames(frame, body, 2);
            const std::vector<rect> rest = header_cells(frame);
            const std::vector<record_item> rows = items_of(frame, widget_kind::TABLE_ROW);
            REQUIRE(rows.size() == 4);
            // Entity's trailing edge from row 3, then Changed by's leading edge from the selected row 1.
            const math::vec2 entity(all_grips(frame)[0].bounds.centre().x, rows[3].bounds.centre().y);
            hold_at(frame, entity, body);
            move_held(frame, entity + math::vec2(30.0f, 0.0f), body);
            check_table_lines(frame, colour_token::LINE2);
            CHECK(rows_strips(frame)[0].has(item_state_flags::HELD));
            CHECK(all_grips(frame)[0].line == colour_token::LINE2);
            CHECK(rows_strips(frame)[0].line == colour_token::LINE2);
            let_go(frame, entity + math::vec2(30.0f, 0.0f), body);
            std::vector<rect> now = header_cells(frame);
            CHECK(now[0].width() == doctest::Approx(rest[0].width() + 30.0f));
            CHECK(now[1].width() == doctest::Approx(rest[1].width()));
            wait(frame, body);
            const math::vec2 changedBy(all_grips(frame)[1].bounds.centre().x, rows[1].bounds.centre().y);
            hold_at(frame, changedBy, body);
            move_held(frame, changedBy - math::vec2(20.0f, 0.0f), body);
            check_table_lines(frame, colour_token::LINE2);
            let_go(frame, changedBy - math::vec2(20.0f, 0.0f), body);
            now = header_cells(frame);
            CHECK(now[3].width() == doctest::Approx(rest[3].width() + 20.0f));
            // The presses in the gaps selected no row and activated none.
            CHECK_FALSE(table.pressed.has_value());
            CHECK(table.activates.empty());
        }
    }

    TEST_CASE("table_view - a divider's strip is only the gap: a row's click selects, its button presses") {
        for (const f32 scale : DIVIDER_SCALES) {
            CAPTURE(scale);
            kit_test::kit_test_frame frame(WIDE_DISPLAY);
            frame.kit().apply_theme(kit_test::builtin("Midnight"), scale);
            table_fixture table = divider_table(scale);
            const std::function<void()> body = [&] {
                table.draw();
            };
            frames(frame, body, 2);
            const std::vector<rect> cells = header_cells(frame);
            const std::vector<record_item> strips = rows_strips(frame);
            const std::vector<record_item> rows = items_of(frame, widget_kind::TABLE_ROW);
            REQUIRE(strips.size() == 2);
            REQUIRE(rows.size() == 4);
            // Each strip lies in the gap between two columns' boxes, clear of every cell's text and controls.
            CHECK(strips[0].bounds.min.x >= cells[0].max.x);
            CHECK(strips[0].bounds.max.x <= cells[1].min.x);
            CHECK(strips[1].bounds.min.x >= cells[2].max.x);
            CHECK(strips[1].bounds.max.x <= cells[3].min.x);
            // A click in the gap of row 2 selects nothing; a click in its Value cell, just past the gap, presses it.
            const f32 y = rows[2].bounds.centre().y;
            click(frame, math::vec2(strips[0].bounds.centre().x, y), body);
            CHECK_FALSE(table.pressed.has_value());
            wait(frame, body);
            click(frame, math::vec2(cells[1].min.x + 1.0f, y), body);
            REQUIRE(table.pressed.has_value());
            CHECK(*table.pressed == 2);
            // The row's unpin button beside the last column still presses.
            wait(frame, body);
            click(frame, math::vec2(cells[4].min.x + 10.0f, y), body);
            REQUIRE(table.unpinned.has_value());
            CHECK(*table.unpinned == 2);
        }
    }

    TEST_CASE("table_view - a wobble of 1 or 2 px on a grip stores nothing, 4 px drags (review round 3, nit 1)") {
        for (const f32 scale : DIVIDER_SCALES) {
            CAPTURE(scale);
            kit_test::kit_test_frame frame(WIDE_DISPLAY);
            frame.kit().apply_theme(kit_test::builtin("Midnight"), scale);
            table_fixture table = divider_table(scale);
            const std::function<void()> body = [&] {
                table.draw();
            };
            frames(frame, body, 2);
            REQUIRE(ImGui::GetIO().MouseDragThreshold * 0.5f == 3.0f);
            const f32 rest = header_cells(frame)[0].width();
            for (const f32 wobble : {1.0f, 2.0f, -2.0f, 4.0f}) {
                CAPTURE(wobble);
                const math::vec2 from = all_grips(frame)[0].bounds.centre();
                wait(frame, body);
                hold_at(frame, from, body);
                move_held(frame, from + math::vec2(wobble, 0.0f), body);
                let_go(frame, from + math::vec2(wobble, 0.0f), body);
                const f32 expected = std::abs(wobble) < 3.0f ? rest : rest + wobble;
                CHECK(header_cells(frame)[0].width() == doctest::Approx(expected));
            }
        }
    }

    TEST_CASE("table_view - a held grip whose pointer position is unknown writes no width (round 3, nit 2)") {
        for (const f32 scale : DIVIDER_SCALES) {
            CAPTURE(scale);
            kit_test::kit_test_frame frame(WIDE_DISPLAY);
            frame.kit().apply_theme(kit_test::builtin("Midnight"), scale);
            table_fixture table = divider_table(scale);
            const std::function<void()> body = [&] {
                table.draw();
            };
            frames(frame, body, 2);
            const std::vector<rect> rest = header_cells(frame);
            const math::vec2 from = all_grips(frame)[0].bounds.centre();
            hold_at(frame, from, body);
            move_held(frame, math::vec2(-FLT_MAX, -FLT_MAX), body);
            const std::vector<rect> lost = header_cells(frame);
            CHECK(lost[0].width() == doctest::Approx(rest[0].width()));
            CHECK(lost[1].width() == doctest::Approx(rest[1].width()));
            let_go(frame, from, body);
            CHECK(header_cells(frame)[0].width() == doctest::Approx(rest[0].width()));
        }
    }

    TEST_CASE("list_view - a resizable log's divider shows the resize pointer from any line, the line stays line2") {
        for (const f32 scale : DIVIDER_SCALES) {
            CAPTURE(scale);
            kit_test::kit_test_frame frame(WIDE_DISPLAY);
            frame.kit().apply_theme(kit_test::builtin("Midnight"), scale);
            list_fixture list = resizable_log(653.0f * scale);
            list.lines.push_back(log_line{"12:03:15.000", "editor", "persist failed", core::log_level::ERR});
            list.lines.push_back(log_line{"12:03:16.000", "jobs", "worker 3 idle", core::log_level::DEBUG});
            const std::function<void()> body = [&] {
                list.draw();
            };
            frames(frame, body, 2);
            const std::vector<record_item> lines = items_of(frame, widget_kind::LOG_ROW);
            REQUIRE(lines.size() == 4);
            const std::vector<record_item> grips = log_grips(frame);
            REQUIRE(grips.size() == 3);
            const f32 width = frame.kit().tokens().px(metric::LINE_WIDTH);
            const auto check_line = [&](usize index, colour_token token) {
                CAPTURE(index);
                const ImDrawList &drawn = *view_window(frame, "log")->DrawList;
                const std::vector<record_item> now = log_grips(frame);
                REQUIRE(now.size() == 3);
                const rect &grip = now[index].bounds;
                const std::vector<rect> runs = runs_in_gap(frame, drawn, token, grip);
                REQUIRE(runs.size() == 1);
                CHECK(runs.front().min.y == lines.front().bounds.min.y);
                CHECK(runs.front().max.y == lines.back().bounds.max.y);
                CHECK(runs.front().width() == width);
                for (const colour_token other : {colour_token::LINE2, colour_token::FAINT, colour_token::ACCENT}) {
                    if (other != token) {
                        CHECK(runs_in_gap(frame, drawn, other, grip).empty());
                    }
                }
            };
            for (usize index = 0; index < grips.size(); ++index) {
                check_line(index, colour_token::LINE2);
            }
            // The pointer over the level's divider at the first, a middle and the last line: all of it line2.
            const f32 x = grips[1].bounds.centre().x;
            for (const usize line : {usize{0}, usize{2}, usize{3}}) {
                CAPTURE(line);
                frame.set_mouse(math::vec2(x, lines[line].bounds.centre().y), false);
                frames(frame, body, 2);
                CHECK(ImGui::GetMouseCursor() == ImGuiMouseCursor_ResizeEW);
                check_line(1, colour_token::LINE2);
                check_line(0, colour_token::LINE2);
                CHECK(log_grips(frame)[1].has(item_state_flags::HOVERED));
                CHECK(log_grips(frame)[1].line == colour_token::LINE2);
            }
            // Pressed on the last line and dragged: line2 along all of it, and the column moves.
            const math::vec2 from(x, lines[3].bounds.centre().y);
            hold_at(frame, from, body);
            move_held(frame, from + math::vec2(30.0f, 0.0f), body);
            check_line(1, colour_token::LINE2);
            CHECK(log_grips(frame)[1].has(item_state_flags::HELD));
            CHECK(log_grips(frame)[1].line == colour_token::LINE2);
            let_go(frame, from + math::vec2(30.0f, 0.0f), body);
            CHECK(log_grips(frame)[1].bounds.min.x == doctest::Approx(grips[1].bounds.min.x + 30.0f));
        }
    }

    TEST_CASE("list_view - a log grip's wobble of 1 or 2 px stores nothing, an unknown pointer writes nothing") {
        for (const f32 scale : DIVIDER_SCALES) {
            CAPTURE(scale);
            kit_test::kit_test_frame frame(WIDE_DISPLAY);
            frame.kit().apply_theme(kit_test::builtin("Midnight"), scale);
            list_fixture list = resizable_log(653.0f * scale);
            const std::function<void()> body = [&] {
                list.draw();
            };
            frames(frame, body, 2);
            REQUIRE(ImGui::GetIO().MouseDragThreshold * 0.5f == 3.0f);
            const f32 rest = log_grips(frame)[1].bounds.min.x;
            // Review round 3, nit 1: the wobble of a click is no drag.
            for (const f32 wobble : {1.0f, 2.0f, -2.0f, 4.0f}) {
                CAPTURE(wobble);
                const math::vec2 from = log_grips(frame)[1].bounds.centre();
                wait(frame, body);
                hold_at(frame, from, body);
                move_held(frame, from + math::vec2(wobble, 0.0f), body);
                let_go(frame, from + math::vec2(wobble, 0.0f), body);
                CHECK(log_grips(frame)[1].bounds.min.x ==
                      doctest::Approx(std::abs(wobble) < 3.0f ? rest : rest + wobble));
            }
            // Review round 3, nit 2: a held grip whose pointer position is lost writes nothing.
            const f32 moved = log_grips(frame)[1].bounds.min.x;
            const math::vec2 from = log_grips(frame)[1].bounds.centre();
            wait(frame, body);
            hold_at(frame, from, body);
            move_held(frame, math::vec2(-FLT_MAX, -FLT_MAX), body);
            CHECK(log_grips(frame)[1].bounds.min.x == doctest::Approx(moved));
            let_go(frame, from, body);
            CHECK(log_grips(frame)[1].bounds.min.x == doctest::Approx(moved));
        }
    }

    TEST_CASE("table_view - narrowed after a drag, a press that slips 3 px up or down keeps the width dragged to") {
        // Management's check of the dividers commit: a drag starts on horizontal travel only, so a press on a grip
        // whose pointer slips down stores nothing, and the width dragged to comes back as the table widens again.
        for (const f32 scale : SCALES) {
            CAPTURE(scale);
            kit_test::kit_test_frame frame(WIDE_DISPLAY);
            frame.kit().apply_theme(kit_test::builtin("Midnight"), scale);
            table_fixture table;
            table.columns[1].resizable = true;
            table.props.size = math::vec2(946.0f * scale, 300.0f);
            const std::function<void()> body = [&] {
                table.draw();
            };
            frames(frame, body, 2);
            REQUIRE(all_grips(frame).size() == 3);
            drag_by(frame, all_grips(frame)[0].bounds.centre(), math::vec2(200.0f * scale, 0.0f), body);
            wait(frame, body);
            REQUIRE(header_cells(frame)[0].width() == doctest::Approx(350.0f * scale));
            table.props.size = math::vec2(650.0f * scale, 300.0f);
            frames(frame, body, 2);
            REQUIRE(header_cells(frame)[0].width() < 340.0f * scale);
            const std::vector<f32> rest = centres_of(all_grips(frame));
            for (const f32 slip : {3.0f, -3.0f}) {
                CAPTURE(slip);
                const math::vec2 from(rest[0], all_grips(frame)[0].bounds.centre().y);
                hold_at(frame, from, body);
                move_held(frame, from + math::vec2(0.0f, slip), body);
                let_go(frame, from + math::vec2(0.0f, slip), body);
                check_grips(centres_of(all_grips(frame)), rest, 0.5f);
                wait(frame, body);
            }
            table.props.size = math::vec2(946.0f * scale, 300.0f);
            frames(frame, body, 2);
            CHECK(header_cells(frame)[0].width() == doctest::Approx(350.0f * scale));
        }
    }

    TEST_CASE("list_view - narrowed after a drag, a press that slips 3 px up or down keeps the width dragged to") {
        // Management's check of the dividers commit: as a table's, a log grip's drag starts on horizontal travel only.
        for (const f32 scale : SCALES) {
            CAPTURE(scale);
            const fixed_text_metrics metrics;
            kit_test::kit_test_frame frame(WIDE_DISPLAY);
            frame.kit().apply_theme(kit_test::builtin("Midnight"), scale);
            frame.kit().set_metrics(&metrics);
            list_fixture list = resizable_log(653.0f * scale);
            const std::function<void()> body = [&] {
                list.draw();
            };
            frames(frame, body, 2);
            REQUIRE(log_grips(frame).size() == 3);
            drag_by(frame, log_grips(frame)[1].bounds.centre(), math::vec2(200.0f * scale, 0.0f), body);
            wait(frame, body);
            const std::vector<f32> wide = centres_of(log_grips(frame));
            list.props.size = math::vec2(353.0f * scale, 200.0f);
            frames(frame, body, 2);
            const std::vector<f32> rest = centres_of(log_grips(frame));
            REQUIRE(rest[1] < wide[1] - 10.0f * scale);
            for (const f32 slip : {3.0f, -3.0f}) {
                CAPTURE(slip);
                const math::vec2 from(rest[1], log_grips(frame)[1].bounds.centre().y);
                hold_at(frame, from, body);
                move_held(frame, from + math::vec2(0.0f, slip), body);
                let_go(frame, from + math::vec2(0.0f, slip), body);
                check_grips(centres_of(log_grips(frame)), rest, 0.5f);
                wait(frame, body);
            }
            list.props.size = math::vec2(653.0f * scale, 200.0f);
            frames(frame, body, 2);
            check_grips(centres_of(log_grips(frame)), wide, 0.5f);
            frame.kit().set_metrics(nullptr);
        }
    }

    TEST_CASE("list_view - in a divider's gap a log line keeps its tooltip, the resize pointer shows and a press "
      "drags") {
        // Management's check of the dividers commit: the strip takes only the left button, so the line under the
        // pointer is hovered there too and shows its cut message whole, as anywhere else on the line.
        const fixed_text_metrics metrics;
        kit_test::kit_test_frame frame(WIDE_DISPLAY);
        frame.kit().apply_theme(kit_test::builtin("Midnight"), 1.0f);
        frame.kit().set_metrics(&metrics);
        list_fixture list = resizable_log(400.0f);
        const std::string message = "client 'grid-sweeper-agent' sent play.persist GameState script.mines and more";
        list.lines.front().message = message;
        const std::function<void()> body = [&] {
            list.draw();
        };
        frames(frame, body, 2);
        const std::vector<record_item> lines = items_of(frame, widget_kind::LOG_ROW);
        REQUIRE(lines.size() == 2);
        const std::vector<record_item> grips = log_grips(frame);
        REQUIRE(grips.size() == 3);
        const auto shown = [&] {
            for (const record_item &item : frame.kit().record().items()) {
                if (item.kind == widget_kind::LABEL && frame.kit().record().text_of(item) == message) {
                    return true;
                }
            }
            return false;
        };
        // The category's grip, just before the message: the tooltip after ImGui's delay, under the resize pointer.
        const math::vec2 gap(grips[2].bounds.centre().x, lines[0].bounds.centre().y);
        frame.set_mouse(gap, false);
        frames(frame, body, 40);
        CHECK(ImGui::GetMouseCursor() == ImGuiMouseCursor_ResizeEW);
        CHECK(items_of(frame, widget_kind::LOG_ROW)[0].has(item_state_flags::HOVERED));
        CHECK(shown());
        // A left press there still drags the column.
        const f32 rest = grips[2].bounds.min.x;
        hold_at(frame, gap, body);
        move_held(frame, gap + math::vec2(20.0f, 0.0f), body);
        let_go(frame, gap + math::vec2(20.0f, 0.0f), body);
        CHECK(log_grips(frame)[2].bounds.min.x == doctest::Approx(rest + 20.0f));
        frame.kit().set_metrics(nullptr);
    }
}
