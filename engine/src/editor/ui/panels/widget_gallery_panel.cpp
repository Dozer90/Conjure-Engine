#include "conjure/editor/ui/panels/widget_gallery_panel.h"

#include "conjure/editor/command_dispatcher.h"
#include "conjure/editor/editor_command.h"
#include "conjure/editor/kit/catalogue.h"
#include "conjure/editor/kit/kit.h"
#include "conjure/editor/log_category.h"
#include "conjure/editor/ui/prompt.h"

#include "conjure/core/assert.h"
#include "conjure/core/json/document.h"
#include "conjure/core/log.h"

#include <algorithm>
#include <array>
#include <span>
#include <string_view>
#include <utility>

// The Widget gallery (docs/design/04b_editor_widget_kit.md 3.16.11, phases 1 to 4): every kit widget in every derived
// state, drawn with the kit alone.

namespace conjure::editor::ui {

    namespace {

        /// <summary>
        /// The gallery's column widths at 100 %: a row's title, then one cell per state, as wide as the inspector's
        /// value slot (198, 3.16.3), so a field or a vector of three shows at its mockup width (48 px components).
        /// They scale with the kit.
        /// </summary>
        constexpr f32 TITLE_COLUMN = 150.0f;
        constexpr f32 STATE_COLUMN = 198.0f;
        constexpr f32 ICON_COLUMN = 28.0f;

        /// <summary>
        /// The gap between two choice cards, in pixels at 100 %.
        /// </summary>
        constexpr f32 CARD_GAP = 8.0f;

        /*-------------------------------------------------------------------*/
        // The sections, drawn from the widget catalogue (3.16.9)

        constexpr std::array<std::string_view, 1> BUTTON_WIDGETS = {"button"};
        constexpr std::array<std::string_view, 6> TOGGLE_WIDGETS = {
            "icon_button", "toggle", "pin_toggle", "checkbox", "nav_row", "choice_card",
        };
        constexpr std::array<std::string_view, 1> DROPDOWN_WIDGETS = {"dropdown"};
        constexpr std::array<std::string_view, 11> FIELD_WIDGETS = {
            "text_field", "search_field", "number_field", "vector_field", "angle_field", "enum_field",
            "reference_field", "colour_swatch", "colour_field", "asset_slot", "path_field",
        };
        constexpr std::array<std::string_view, 6> PASSIVE_WIDGETS = {
            "label", "badge", "dot", "segmented", "separator", "progress",
        };
        constexpr std::array<std::string_view, 3> STRIP_WIDGETS = {"toolbar_strip", "toolbar_group", "status_strip"};
        constexpr std::array<std::string_view, 7> POPUP_WIDGETS = {
            "popup_menu", "menu_item", "menu_separator", "menu", "popup_list", "modal_dialog", "context_menu",
        };
        constexpr std::array<std::string_view, 6> VIEW_WIDGETS = {
            "tree_view", "table_view", "table_row", "list_view", "grid_view", "empty_state",
        };
        // The sparkline shows the value under the pointer in a tooltip of its own (show_tooltip).
        constexpr std::array<std::string_view, 4> COLOUR_WIDGETS = {
            "sparkline", "show_tooltip", "colour_picker", "gradient_stops",
        };
        constexpr std::array<std::string_view, 8> INSPECTOR_WIDGETS = {
            "property_grid", "property_section", "property_row", "property_group", "tooltip", "banner", "picture",
            "overlay_card",
        };

        constexpr std::array<widget_gallery_panel::section_desc, 12> SECTIONS = {{
            {"buttons", "Buttons", BUTTON_WIDGETS},
            {"toggles", "Icon buttons and toggles", TOGGLE_WIDGETS},
            {"dropdowns", "Dropdowns", DROPDOWN_WIDGETS},
            {"fields", "Fields", FIELD_WIDGETS},
            {"marks", "Field marks", {}},
            {"passive", "Passive widgets", PASSIVE_WIDGETS},
            {"icons", "Icons", {}},
            {"strips", "Toolbar and status strips", STRIP_WIDGETS},
            {"popups", "Menus and popups", POPUP_WIDGETS},
            {"views", "Data views", VIEW_WIDGETS},
            {"colours", "Colours and charts", COLOUR_WIDGETS},
            {"inspector", "Inspector, picture", INSPECTOR_WIDGETS},
        }};

        /// <summary>
        /// The section 'key' names; asserts on a key no section has and returns the first.
        /// </summary>
        [[nodiscard]] const widget_gallery_panel::section_desc &section_of(std::string_view key) noexcept {
            for (const widget_gallery_panel::section_desc &section : SECTIONS) {
                if (section.key == key) {
                    return section;
                }
            }
            CONJURE_ASSERT(false, "the Widget gallery has no section '{}'", key);
            return SECTIONS.front();
        }

        [[nodiscard]] f32 scaled(f32 width) {
            return width * kit::require_kit().tokens().scale;
        }

        /// <summary>
        /// A widget of 'size' at the left of a cell, centred vertically.
        /// </summary>
        [[nodiscard]] kit::rect at_left(const kit::rect &cell, const math::vec2 &size) noexcept {
            const f32 top = kit::centre_in(cell.min.y, cell.height(), size.y);
            const f32 width = std::min(size.x, cell.width());
            return kit::rect{math::vec2(cell.min.x, top), math::vec2(cell.min.x + width, top + size.y)};
        }

        /// <summary>
        /// A cell's full width at a height, centred vertically (fields fill their cell).
        /// </summary>
        [[nodiscard]] kit::rect across(const kit::rect &cell, f32 height) noexcept {
            const f32 top = kit::centre_in(cell.min.y, cell.height(), height);
            return kit::rect{math::vec2(cell.min.x, top), math::vec2(cell.max.x, top + height)};
        }

        /// <summary>
        /// Runs a cell's body in the state of its column: rest, hovered, held, focused (previewed) or disabled.
        /// </summary>
        template <typename BodyType>
        void in_state(usize column, BodyType &&body) {
            using kit::item_state_flags;
            switch (column) {
                case 1: {
                    const kit::state_preview_scope preview(item_state_flags::HOVERED);
                    body();
                    break;
                }
                case 2: {
                    const kit::state_preview_scope preview(item_state_flags::HOVERED | item_state_flags::HELD);
                    body();
                    break;
                }
                case 3: {
                    const kit::state_preview_scope preview(item_state_flags::FOCUSED);
                    body();
                    break;
                }
                case 4: {
                    const kit::disabled_scope disabled(true);
                    body();
                    break;
                }
                default:
                    body();
                    break;
            }
        }

        /// <summary>
        /// One section of the gallery for its lifetime: its key on the id stack, so every widget of the section gets
        /// an id no other section's widget has (Buttons and Icon buttons both have a "play" row, Fields and Field
        /// marks a "number" one), and its header: the title in a sub strip, with the catalogue's names and summaries
        /// of its widgets in the title's tooltip, and the titles of its columns. Cannot be copied or moved.
        /// </summary>
        class gallery_section final {
            private:
                kit::id_scope mIds;     // no default initialiser: an id scope pushes its key when it is made

            public:
                gallery_section(
                  const widget_gallery_panel::section_desc &section,
                  std::string_view hint,
                  std::span<const std::string_view> columns
                ) :
                    mIds(section.key) {
                    kit::toolbar_strip header("header", kit::strip_size::SUB);
                    const kit::rect titleCell = header.slot(scaled(TITLE_COLUMN));
                    kit::label({section.title, kit::type_role::HEADING, kit::colour_token::STRONG}, titleCell);
                    (void) kit::tooltip(hint);
                    for (const std::string_view column : columns) {
                        const kit::rect cell = header.slot(scaled(STATE_COLUMN));
                        kit::label({column, kit::type_role::CAPTION, kit::colour_token::FAINT}, cell);
                    }
                }

                ~gallery_section() = default;

                gallery_section(const gallery_section &) = delete;
                gallery_section &operator=(const gallery_section &) = delete;
                gallery_section(gallery_section &&) = delete;
                gallery_section &operator=(gallery_section &&) = delete;
        };

        /// <summary>
        /// A table row: its title, then one cell per state, each drawn by body(column, cell) in its state.
        /// </summary>
        template <typename BodyType>
        void state_row(std::string_view key, std::string_view title, BodyType &&body) {
            const kit::id_scope ids(key);
            kit::toolbar_strip row("row", kit::strip_size::TOOL);
            kit::label({title, kit::type_role::BODY, kit::colour_token::MUTED}, row.slot(scaled(TITLE_COLUMN)));
            for (usize column = 0; column < widget_gallery_panel::STATES.size(); ++column) {
                const kit::rect cell = row.slot(scaled(STATE_COLUMN));
                const kit::id_scope cellIds(static_cast<u64>(column));
                in_state(column, [&] {
                    body(column, cell);
                });
            }
        }

        /// <summary>
        /// A row of cells, one per sample, each drawn by body(index, cell) at rest.
        /// </summary>
        template <typename BodyType>
        void sample_row(std::string_view key, std::string_view title, usize count, BodyType &&body) {
            const kit::id_scope ids(key);
            kit::toolbar_strip row("row", kit::strip_size::TOOL);
            kit::label({title, kit::type_role::BODY, kit::colour_token::MUTED}, row.slot(scaled(TITLE_COLUMN)));
            for (usize index = 0; index < count; ++index) {
                const kit::rect cell = row.slot(scaled(STATE_COLUMN));
                const kit::id_scope cellIds(static_cast<u64>(index));
                body(index, cell);
            }
        }

        [[nodiscard]] math::vec2 measured(const auto &props) {
            const kit::kit_context &context = kit::require_kit();
            return kit::measure(props, context.metrics(), context.tokens());
        }

        /*-------------------------------------------------------------------*/
        // Samples

        struct button_sample {
            std::string_view key = {};
            std::string_view title = {};
            kit::button_props props = {};
        };

        struct toggle_sample {
            std::string_view key = {};
            std::string_view title = {};
            kit::toggle_props props = {};
        };

        // The tools of the Segmented sample; the toolbar specimen shows the first TOOLBAR_TOOLS, as the editor's
        // transform group: Select, Move, Rotate, Scale (editor UX round 2, item 1; tool.rect is not the editor's).
        constexpr std::array<std::string_view, 5> TOOL_ICONS = {
            "tool.select", "tool.move", "tool.rotate", "tool.scale", "tool.rect",
        };

        constexpr std::array<std::string_view, 5> TOOL_NAMES = {
            "Select (Q)", "Move (W)", "Rotate (E)", "Scale (R)", "Rect (T)",
        };

        constexpr usize TOOLBAR_TOOLS = 4;
        static_assert(TOOLBAR_TOOLS <= TOOL_ICONS.size());

        // The widest text the toolbar specimen's snap step usually shows, so the field keeps one width (the editor's).
        constexpr std::string_view WIDGET_GALLERY_PANEL_SNAP_STEP_SAMPLE = "00.00";

        // The editor's least step: ImGuizmo silently skips steps near zero.
        constexpr f64 WIDGET_GALLERY_PANEL_MIN_SNAP_STEP = 0.001;

        constexpr std::string_view THEME_MENU = "theme_menu";   // the theme row's menu of built-in themes

        constexpr std::array<std::string_view, 5> MARK_COLUMNS = {
            "Persisted", "Invalid", "Read only", "Mixed", "All four",
        };

        constexpr std::array<kit::field_mark_flags, 5> MARKS = {
            kit::field_mark_flags::PERSISTED,
            kit::field_mark_flags::INVALID,
            kit::field_mark_flags::READ_ONLY,
            kit::field_mark_flags::MIXED,
            kit::field_mark_flags::PERSISTED | kit::field_mark_flags::INVALID | kit::field_mark_flags::READ_ONLY |
              kit::field_mark_flags::MIXED,
        };

        /// <summary>
        /// The sample menu's rows that show a state by preview (kit::state_preview_scope): hovered, held, focused.
        /// </summary>
        struct previewed_row {
            std::string_view key = {};
            std::string_view label = {};
            kit::item_state_flags state = kit::item_state_flags::NONE;
        };

        constexpr std::array<previewed_row, 3> PREVIEWED_ROWS = {{
            {"menu_hovered", "Hovered", kit::item_state_flags::HOVERED},
            {"menu_held", "Held", kit::item_state_flags::HOVERED | kit::item_state_flags::HELD},
            {"menu_focused", "Focused", kit::item_state_flags::FOCUSED},
        }};

        // The sample popup list: a value row and a note row, a pin and one on an entity destroyed in play (3.16.11).
        constexpr std::array<kit::list_row, 2> PIN_ROWS = {{
            {.text = "Player > Transform > position", .detail = "(1.00, 2.00, 0.00)"},
            {
              .text = "7f3c2a10 > Sprite > colour",
              .detail = "destroyed in play: skipped at Stop",
              .detailRole = kit::type_role::BODY,
              .detailColour = kit::colour_token::FAINT,
            },
        }};

        // Editor UX round 2, item 14: a field is pinned with Alt+click (an unpinned row shows its pin only under the
        // pointer).
        constexpr std::string_view EMPTY_PINS = "No pins: Alt+click a field in the Inspector to pin it.";

        // The sample popups open at their opener's id stack level, in its cell, and go under it (the opener is the
        // item submitted last).

        /// <summary>
        /// A dropdown in a cell that opens a popup menu whose rows show every state a menu row has: rest, the three
        /// previews, disabled, checked, with an icon, in the error tone, after a separator, and a submenu.
        /// </summary>
        void sample_menu(const kit::rect &cell) {
            const kit::dropdown_props opener = {.label = "Menu", .open = kit::is_popup_open("menu")};
            if (kit::dropdown("menu_open", opener, at_left(cell, measured(opener)))) {
                kit::open_popup("menu");
            }
            const kit::popup_menu menu("menu");
            if (!menu.open()) {
                return;
            }
            (void) kit::menu_item("menu_rest", {.label = "Rest", .shortcut = "Ctrl+R"});
            for (const previewed_row &row : PREVIEWED_ROWS) {
                const kit::state_preview_scope preview(row.state);
                (void) kit::menu_item(row.key, {.label = row.label, .shortcut = "Ctrl+R"});
            }
            (void) kit::menu_item("menu_disabled", {.label = "Disabled", .shortcut = "Ctrl+R", .enabled = false});
            (void) kit::menu_item("menu_checked", {.label = "Checked", .checked = true});
            (void) kit::menu_item("menu_icon", {.label = "With an icon", .icon = "history.undo"});
            kit::menu_separator();
            (void) kit::menu_item("menu_error", {.label = "Error tone", .shortcut = "Del", .emphasis = kit::tone::ERR});
            if (const kit::menu submenu("menu_submenu", {.label = "Submenu"}); submenu.open()) {
                (void) kit::menu_item("menu_first", {.label = "First"});
                (void) kit::menu_item("menu_second", {.label = "Second"});
            }
        }

        /// <summary>
        /// A button in a cell that opens a popup list: PIN_ROWS, or no rows and the list's one line.
        /// </summary>
        void sample_list(const kit::rect &cell, bool empty) {
            const std::string_view key = empty ? "empty" : "pins";
            const kit::button_props opener = {.label = empty ? "Empty list" : "List"};
            if (kit::button(empty ? "empty_open" : "pins_open", opener, at_left(cell, measured(opener)))) {
                kit::open_popup(key);
            }
            const std::span<const kit::list_row> rows = empty ? std::span<const kit::list_row>() : PIN_ROWS;
            (void) kit::popup_list(key, rows, {.empty = EMPTY_PINS});
        }

        /// <summary>
        /// A button in a cell that opens a modal dialog with a body line and its three buttons.
        /// </summary>
        void sample_dialog(const kit::rect &cell) {
            const kit::button_props opener = {.label = "Dialog"};
            if (kit::button("dialog_open", opener, at_left(cell, measured(opener)))) {
                kit::open_popup("dialog");
            }
            kit::modal_dialog dialog("dialog");
            if (!dialog.open()) {
                return;
            }
            prompt question("Unsaved Changes");
            string_builder line("Save your changes to ");
            question.add_text_line(std::move(line.append_asset_ref("grid_sweeper", icons::SCENE).append("?")));
            question.add_button("Save", button_look::PRIMARY);
            question.add_button("Don't Save");
            question.add_button("Cancel");
            if (question.draw(dialog)) {
                dialog.close();
            }
        }

        /// <summary>
        /// A button in a cell whose context menu a right click opens at the pointer: the rows of a panel tab's context
        /// menu (3.16.8), Close others disabled as for a panel alone in its node.
        /// </summary>
        void sample_context_menu(const kit::rect &cell) {
            const kit::button_props opener = {.label = "Right-click"};
            (void) kit::button("context_open", opener, at_left(cell, measured(opener)));
            const kit::context_menu menu("context");
            if (!menu.open()) {
                return;
            }
            (void) kit::menu_item("context_close", {.label = "Close"});
            (void) kit::menu_item("context_others", {.label = "Close others", .enabled = false});
            (void) kit::menu_item("context_undock", {.label = "Undock"});
            kit::menu_separator();
            (void) kit::menu_item("context_reset", {.label = "Reset layout"});
        }

        /*-------------------------------------------------------------------*/
        // The data views and the sample inspector (phase 3)

        /// <summary>
        /// The views' and the sample inspector's sizes at 100 %, the mockup's (3.16.3): the hierarchy column, the
        /// bottom dock's halves, the inspector column, and a picture of the Scene view's proportions beside the
        /// inspector. They scale with the kit.
        /// </summary>
        constexpr f32 TREE_WIDTH = 262.0f;
        constexpr f32 TABLE_WIDTH = 946.0f;
        constexpr f32 LOG_WIDTH = 652.0f;
        constexpr f32 HISTORY_WIDTH = 340.0f;
        constexpr f32 EMPTY_STATE_HEIGHT = 140.0f;
        constexpr f32 INSPECTOR_WIDTH = 340.0f;
        constexpr f32 PICTURE_WIDTH = 640.0f;
        constexpr f32 PICTURE_HEIGHT = 300.0f;
        constexpr f32 COLUMN_GAP = 16.0f;

        /// <summary>
        /// A node of the sample hierarchy (the mockup's, 3.16.3), in pre-order, and what its row shows. The tree is in
        /// play, as the Hierarchy draws it then: a pin and the change dot in columns of their own, kept on every row
        /// (kit::tree_row::markers), no pin text (editor UX round 2, item 15). The pinned rows are the sample Persist
        /// table's entities: Camera and GameState with every change pinned (no dot), Cell (19) with a change no pin
        /// covers too (the dot); Cell (1) changed and not pinned.
        /// </summary>
        struct tree_sample {
            std::string_view name = {};
            std::string_view icon = {};
            std::string_view count = {};
            u16 depth = 0;
            bool hasChildren = false;
            bool heading = false;
            bool dimmed = false;
            bool changed = false;
            bool pinned = false;
        };

        constexpr std::array<tree_sample, 10> TREE_SAMPLES = {{
            {.name = "grid_sweeper", .icon = "entity.scene", .hasChildren = true, .heading = true},
            {.name = "Camera", .icon = "entity.camera", .depth = 1, .pinned = true},
            {.name = "GameState", .icon = "entity.script", .depth = 1, .pinned = true},
            {.name = "Board", .icon = "entity.group", .count = "64", .depth = 1, .hasChildren = true},
            {.name = "Cell", .icon = "entity.prefab", .depth = 2},
            {.name = "Cell (1)", .icon = "entity.prefab", .depth = 2, .changed = true},
            {.name = "Cell (19)", .icon = "entity.prefab", .depth = 2, .changed = true, .pinned = true},
            {.name = "Cell (20)", .icon = "entity.prefab", .depth = 2},
            {.name = "Cell (21)", .icon = "entity.prefab", .depth = 2, .dimmed = true},
            {.name = "Lights", .icon = "entity.group", .depth = 1, .dimmed = true},
        }};

        // The levels a sample node lies at: a row's parent is the last row seen one level up.
        constexpr u16 TREE_LEVELS = 3;
        static_assert(TREE_SAMPLES.size() <= 32, "the collapsed nodes are a bit each of a u32");
        static_assert(std::ranges::all_of(TREE_SAMPLES, [](const tree_sample &node) {
            return node.depth < TREE_LEVELS;
        }));

        // The node shown being renamed, and the node the sample drop line follows (a row dragged after Cell (1)).
        constexpr usize RENAMED_NODE = 7;
        constexpr usize DROP_NODE = 5;

        // The Persist table's columns (3.16.3, "150 170 1fr ... 26"): the "Changed by" column is a data gap until its
        // attribution exists (3.16.11), so the sample leaves it out as the panel will.
        constexpr std::array<kit::table_column, 4> WIDGET_GALLERY_PANEL_PIN_COLUMNS = {{
            {.header = "Entity", .track = {kit::slot_kind::FIXED, 150.0f}, .sortable = true, .resizable = true},
            {.header = "Value", .track = {kit::slot_kind::FIXED, 170.0f}, .sortable = true, .resizable = true},
            {.header = "Edit, before to now", .track = {kit::slot_kind::FILL, 0.0f, 1.0f}},
            {.header = "", .track = {kit::slot_kind::FIXED, 26.0f}},
        }};

        /// <summary>
        /// A row of the sample Persist table: the pin's entity and value, and the edit from before to now.
        /// </summary>
        struct pin_sample {
            std::string_view entity = {};
            std::string_view value = {};
            std::string_view before = {};
            std::string_view after = {};
        };

        constexpr std::array<pin_sample, 4> PIN_SAMPLES = {{
            {"Cell (19)", "transform.position", "(-1.5, -0.5, 0)", "(-1.25, -0.5, 0)"},
            {"Cell (19)", "sprite.colour", "#ffffff", "#ffe2b8"},
            {"Camera", "whole entity", "ortho 10, z 10", "ortho 9, z 10"},
            {"GameState", "script.mines", "10", "12"},
        }};

        constexpr std::string_view EDIT_ARROW = " \xe2\x86\x92 ";

        // The console's lines, one in every level (3.16.3, .log); the first is long enough to end in an ellipsis.
        constexpr std::array<kit::log_line, 6> LOG_SAMPLES = {{
            {
              "12:02:41.118",
              "engine",
              "startup scene 'assets://scenes/grid_sweeper.scene.json' loaded with 67 entities and 3 scripts",
              core::log_level::INFO,
            },
            {"12:03:07.402", "editor", "play started, scene snapshot taken", core::log_level::DEBUG},
            {"12:03:09.716", "game", "GameState: board 8 x 8, 10 mines, state playing", core::log_level::TRACE},
            {"12:03:14.508", "audio", "clip 'audio/flag.ogg' not imported yet", core::log_level::WARN},
            {"12:03:16.220", "editor", "persist: Cell (19) has no component sprite.glow", core::log_level::ERR},
            {"12:03:18.930", "renderer", "device lost: the swapchain could not be created", core::log_level::FATAL},
        }};

        /// <summary>
        /// An entry of the sample undo history: its label and what made it.
        /// </summary>
        struct history_sample {
            std::string_view label = {};
            std::string_view detail = {};
        };

        constexpr std::array<history_sample, 5> HISTORY_SAMPLES = {{
            {"Create entity", "hierarchy"},
            {"Move Cell (19)", "gizmo drag"},
            {"Set Sprite > Colour", "inspector"},
            {"Rename Board", "AI client"},
            {"Delete Cell (22)", "hierarchy"},
        }};

        constexpr std::array<std::string_view, 3> SPACES = {"World", "Local", "Screen"};

        // The enum field with a name disabled, as the Project Settings MSAA row shows on a GPU without 8x.
        constexpr std::array<std::string_view, 4> CHOICE_NAMES = {"Off", "2x", "4x", "8x"};
        constexpr std::array<bool, 4> CHOICE_ENABLED = {true, true, true, false};

        // A unit after a number is a space apart (the degree sign of an angle field is not).
        constexpr std::string_view SPEED_UNIT = " m/s";

        // The asset slots' preview colour (a light cell texture), as the Fields section's.
        constexpr theme_colour THUMBNAIL = {0xd6, 0xdb, 0xe3, 0xff};

        /// <summary>
        /// A tile of the sample asset grid: its caption, its type icon and its path (the drag's payload and its hint).
        /// </summary>
        struct tile_sample {
            std::string_view caption = {};
            std::string_view icon = {};
            std::string_view path = {};
            bool dimmed = false;
        };

        // The sample project's assets: without a thumbnail source yet, each shows its type's icon (3.16.11).
        constexpr std::array<tile_sample, 9> TILE_SAMPLES = {{
            {"grid_sweeper", "entity.scene", "assets://scenes/grid_sweeper.scene.json"},
            {"cell", "entity.prefab", "assets://prefabs/cell.prefab.json"},
            {"cell_open", "component.sprite", "assets://textures/cell_open.png"},
            {"cell_hidden", "component.sprite", "assets://textures/cell_hidden.png"},
            {"flag", "component.sprite", "assets://textures/flag.png"},
            {"CellBehaviour", "component.script", "assets://scripts/CellBehaviour.cs"},
            {"GameState", "component.script", "assets://scripts/GameState.cs"},
            {"camera_rig", "entity.camera", "assets://prefabs/camera_rig.prefab.json"},
            {"old_board", "entity.group", "assets://prefabs/old_board.prefab.json", true},
        }};

        // The sample grid's size, at 100 %: two rows of tiles (100 px), GAP_ROW (6) above each and below the last, so
        // the view shows them whole and does not scroll.
        constexpr f32 GRID_WIDTH = 560.0f;
        constexpr f32 GRID_HEIGHT = 218.0f;

        // The Profiler's frame times, a minute of a 60 Hz game with a hitch: the sparkline's sample (in ms).
        constexpr std::array<f32, 60> FRAME_TIMES = {{
            16.4f, 16.7f, 16.6f, 16.9f, 16.5f, 16.7f, 16.8f, 16.6f, 17.1f, 16.6f,
            16.5f, 16.7f, 16.6f, 18.2f, 16.7f, 16.6f, 16.6f, 16.8f, 16.7f, 16.6f,
            16.5f, 16.7f, 29.4f, 21.3f, 16.9f, 16.6f, 16.7f, 16.6f, 16.8f, 16.5f,
            16.6f, 16.7f, 16.6f, 16.7f, 16.9f, 16.6f, 16.5f, 16.7f, 16.6f, 16.8f,
            16.7f, 16.6f, 17.4f, 16.6f, 16.7f, 16.6f, 16.5f, 16.7f, 16.6f, 16.8f,
            16.7f, 16.6f, 16.6f, 16.7f, 16.9f, 16.6f, 16.7f, 16.6f, 16.5f, 16.7f,
        }};

        // The phase 4 samples' widths, at 100 %: the sparkline and the gradient editor as wide as the inspector.
        constexpr f32 CHART_WIDTH = 340.0f;

        /// <summary>
        /// A caption over a view: what the sample shows.
        /// </summary>
        void view_title(std::string_view title) {
            kit::label({title, kit::type_role::BODY, kit::colour_token::MUTED});
        }
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // widget_gallery_panel

    widget_gallery_panel::widget_gallery_panel() :
        editor_panel("Widget gallery", false) {
        mHints.reserve(SECTIONS.size());
        for (const section_desc &section : SECTIONS) {
            mHints.push_back(section_hint(section));
        }
    }

    widget_gallery_panel::~widget_gallery_panel() = default;

    void widget_gallery_panel::decorate(editor_context &context, kit::panel_shell &shell) {
        (void) context;
        shell.set_floating_size(math::vec2(FLOATING_WIDTH, FLOATING_HEIGHT));
    }

    void widget_gallery_panel::draw_contents(editor_context &context, kit::panel_shell &shell) {
        (void) shell;
        if (kit::current() == nullptr) {
            return;
        }
        // A stock ImGui widget here would show the canary (3.16.7): the gallery is drawn with the kit alone.
        const kit::stock_canary_scope canary;
        draw_theme_row(context);
        kit::label({
          "Every widget of the kit in every state it derives, in the current theme. The Rest column is live; the "
          "Hovered, Held and Focused columns are previews.",
          kit::type_role::CAPTION,
          kit::colour_token::FAINT
        });
        draw_buttons();
        draw_toggles();
        draw_dropdowns();
        draw_fields();
        draw_marks();
        draw_passive();
        draw_icons();
        draw_strips();
        draw_popups();
        draw_views();
        draw_colours();
        draw_inspector();
    }

    std::span<const widget_gallery_panel::section_desc> widget_gallery_panel::sections() noexcept {
        return SECTIONS;
    }

    std::string widget_gallery_panel::section_hint(const section_desc &section) {
        std::string hint = {};
        for (const std::string_view name : section.widgets) {
            const kit::widget_desc *widget = kit::find_widget_desc(name);
            if (widget == nullptr) {
                continue;
            }
            if (!hint.empty()) {
                hint += '\n';
            }
            hint += widget->name;
            hint += ": ";
            hint += widget->summary;
        }
        return hint;
    }

    std::string_view widget_gallery_panel::hint_of(std::string_view key) const noexcept {
        for (usize index = 0; index < SECTIONS.size() && index < mHints.size(); ++index) {
            if (SECTIONS[index].key == key) {
                return mHints[index];
            }
        }
        return {};
    }

    core::result<void> widget_gallery_panel::show_theme(editor_context &context, std::string_view name) {
        command_request request = {};
        request.name = "editor.theme.set";
        request.args = core::json::object({{"name", name}});
        const core::result<core::json::document> ran = context.dispatcher().execute(request);
        if (!ran.has_value()) {
            mMessage = std::string(ran.get_error().message());
            CONJURE_LOG_WARN(LOG_EDITOR, "ui: the Widget gallery could not show {}: {}", name, mMessage);
            return ran.get_error();
        }
        mMessage.clear();
        return core::result<void>::success();
    }

    void widget_gallery_panel::draw_theme_row(editor_context &context) {
        // A dropdown and its menu of every built-in theme: the owner's round 2 addendum adds about fifteen, more than
        // a segmented row holds across the panel.
        const std::span<const theme> themes = builtin_themes();
        const std::optional<theme> &shown = kit::require_kit().applied_theme();
        const std::string_view shownName = shown.has_value() ? std::string_view(shown->name) : std::string_view("None");
        kit::toolbar_strip row("themes", kit::strip_size::SUB);
        kit::label({"Theme", kit::type_role::BODY, kit::colour_token::MUTED});
        const kit::dropdown_props opener = {.label = shownName, .open = kit::is_popup_open(THEME_MENU)};
        if (kit::dropdown("theme", opener)) {
            kit::open_popup(THEME_MENU);
        }
        if (const kit::popup_menu menu(THEME_MENU); menu.open()) {
            for (const theme &each : themes) {
                const bool checked = shown.has_value() && shown->name == each.name;
                if (kit::menu_item(each.name, {.label = each.name, .checked = checked})) {
                    (void) show_theme(context, each.name);
                }
            }
        }
        if (!mMessage.empty()) {
            kit::label({mMessage, kit::type_role::CAPTION, kit::colour_token::ERR});
        }
    }

    void widget_gallery_panel::draw_buttons() {
        using kit::button_look;
        using kit::control_height;
        const std::array<button_sample, 11> samples = {{
            {"framed", "Framed", {.label = "Pivot", .detail = "Local"}},
            {"icon", "Icon, mono detail", {.label = "Snap", .icon = "snap.grid", .detail = "0.5", .monoDetail = true}},
            {"chevron", "Chevron", {.label = "Layout", .detail = "Default", .dropdown = true}},
            {"shortcut", "Shortcut hint", {.label = "Focus", .shortcut = "F", .height = control_height::SMALL}},
            {"ghost", "Ghost", {.label = "File", .look = button_look::GHOST, .height = control_height::TINY}},
            {"dashed", "Dashed", {
              .label = "Add component",
              .icon = "action.add",
              .look = button_look::DASHED,
              .height = control_height::LARGE,
              .iconSize = kit::metric::ICON_SMALL,
            }},
            {"primary", "Primary", {.label = "Apply", .look = button_look::PRIMARY, .height = control_height::SMALL}},
            {"persist", "Persist tone", {
              .label = "Persist 4",
              .icon = "persist.pin",
              .emphasis = kit::tone::PERSIST,
              .iconSize = kit::metric::PIN_ICON,
            }},
            {"persist_open", "Persist tone, open", {
              .label = "Persist 4",
              .icon = "persist.pin",
              .emphasis = kit::tone::PERSIST,
              .iconSize = kit::metric::PIN_ICON,
              .open = true,
            }},
            {"delete", "Destructive", {.label = "Permanently Delete", .emphasis = kit::tone::ERR}},
            {"play", "Play tone", {.label = "Playing", .emphasis = kit::tone::PLAY}},
        }};
        const gallery_section section(section_of("buttons"), hint_of("buttons"), STATES);
        for (const button_sample &sample : samples) {
            state_row(sample.key, sample.title, [&](usize, const kit::rect &cell) {
                (void) kit::button("button", sample.props, at_left(cell, measured(sample.props)));
            });
        }
    }

    void widget_gallery_panel::draw_toggles() {
        using kit::icon_button_size;
        const gallery_section section(section_of("toggles"), hint_of("toggles"), STATES);
        const kit::icon_button_props select = {"tool.select", "Select (Q)"};
        state_row("icon", "Icon button", [&](usize, const kit::rect &cell) {
            (void) kit::icon_button("button", select, at_left(cell, measured(select)));
        });
        const kit::icon_button_props action = {
          .icon = "action.add",
          .label = "Create entity",
          .size = icon_button_size::HEADER,
          .iconSize = kit::metric::ICON_SMALL,
        };
        state_row("action", "Header action", [&](usize, const kit::rect &cell) {
            (void) kit::icon_button("button", action, at_left(cell, measured(action)));
        });
        const kit::icon_button_props play = {
          .icon = "play.play",
          .label = "Play (F5)",
          .size = icon_button_size::PLAY,
          .iconSize = kit::metric::ICON,
          .iconColour = kit::colour_token::PLAY,
        };
        state_row("play", "Play button", [&](usize, const kit::rect &cell) {
            (void) kit::icon_button("button", play, at_left(cell, measured(play)));
        });
        const std::array<toggle_sample, 4> toggles = {{
            {"off", "Toggle, off", {.icon = "tool.rotate", .label = "Rotate (E)"}},
            {"on", "Toggle, on", {.icon = "tool.move", .label = "Move (W)", .on = true}},
            {"pause", "Toggle, play tone", {
              .icon = "play.pause",
              .label = "Pause",
              .size = icon_button_size::PLAY,
              .iconSize = kit::metric::ICON,
              .emphasis = kit::tone::PLAY,
              .on = true,
            }},
            {"labelled", "Toggle, labelled", {.icon = "tool.scale", .label = "Scale", .on = true, .showLabel = true}},
        }};
        for (const toggle_sample &sample : toggles) {
            state_row(sample.key, sample.title, [&](usize, const kit::rect &cell) {
                (void) kit::toggle("toggle", sample.props, at_left(cell, measured(sample.props)));
            });
        }
        for (const bool on : {false, true}) {
            const kit::pin_toggle_props pin = {on ? "Persist (on)" : "Persist (off)", {}, on};
            state_row(on ? "pin_on" : "pin_off", on ? "Pin, on" : "Pin, off", [&](usize, const kit::rect &cell) {
                (void) kit::pin_toggle("pin", pin, at_left(cell, measured(pin)));
            });
        }
        const kit::pin_toggle_props partial = {.label = "Persist (part of it pinned)", .partial = true};
        state_row("pin_partial", "Pin, partial", [&](usize, const kit::rect &cell) {
            (void) kit::pin_toggle("pin", partial, at_left(cell, measured(partial)));
        });
        const kit::pin_toggle_props covered = {.label = "Persisted with its entity", .covered = true};
        state_row("pin_covered", "Pin, covered", [&](usize, const kit::rect &cell) {
            (void) kit::pin_toggle("pin", covered, at_left(cell, measured(covered)));
        });
        for (const bool checked : {false, true}) {
            const kit::checkbox_props box = {checked ? "Grid" : "Bounds", checked};
            const std::string_view title = checked ? "Checkbox, ticked" : "Checkbox, clear";
            state_row(checked ? "ticked" : "clear", title, [&](usize, const kit::rect &cell) {
                (void) kit::checkbox("checkbox", box, at_left(cell, measured(box)));
            });
        }
        const kit::checkbox_props some = {.label = "Materials", .partly = true};
        state_row("partly", "Checkbox, partly", [&](usize, const kit::rect &cell) {
            (void) kit::checkbox("checkbox", some, at_left(cell, measured(some)));
        });
        for (const bool selected : {false, true}) {
            const kit::nav_row_props page = {.label = selected ? "Graphics" : "Themes", .selected = selected};
            const std::string_view title = selected ? "Page, shown" : "Page";
            state_row(selected ? "page_shown" : "page", title, [&](usize, const kit::rect &cell) {
                (void) kit::nav_row("page", page, across(cell, measured(page).y));
            });
        }
        // Two cards side by side, the second one chosen: they are far taller than a table row.
        const kit::choice_card_props card = {.label = "Intersect"};
        const kit::choice_card_props chosen = {.label = "Origin", .selected = true};
        const math::vec2 size = measured(card);
        const kit::rect place = kit::rect::at(kit::layout_cursor(), size);
        (void) kit::choice_card("card", card, place);
        const math::vec2 beside(place.max.x + scaled(CARD_GAP), place.min.y);
        (void) kit::choice_card("card_chosen", chosen, kit::rect::at(beside, size));
    }

    void widget_gallery_panel::draw_dropdowns() {
        using kit::dropdown_look;
        const gallery_section section(section_of("dropdowns"), hint_of("dropdowns"), STATES);
        for (const bool open : {false, true}) {
            const kit::dropdown_props button = {.label = "Layout", .value = "Default", .open = open};
            const std::string_view title = open ? "Button, open" : "Button";
            state_row(open ? "button_open" : "button", title, [&](usize, const kit::rect &cell) {
                (void) kit::dropdown("dropdown", button, at_left(cell, measured(button)));
            });
        }
        for (const bool open : {false, true}) {
            const kit::dropdown_props field = {
              .value = "World",
              .look = dropdown_look::FIELD,
              .height = kit::control_height::TINY,
              .open = open,
            };
            const std::string_view title = open ? "Field, open" : "Field";
            state_row(open ? "field_open" : "field", title, [&](usize, const kit::rect &cell) {
                (void) kit::dropdown("dropdown", field, across(cell, measured(field).y));
            });
        }
        const kit::dropdown_props placeholder = {
          .value = "Choose a layer",
          .look = dropdown_look::FIELD,
          .height = kit::control_height::TINY,
          .placeholder = true,
        };
        state_row("field_placeholder", "Field, placeholder", [&](usize, const kit::rect &cell) {
            (void) kit::dropdown("dropdown", placeholder, across(cell, measured(placeholder).y));
        });
    }

    void widget_gallery_panel::draw_fields() {
        const kit::token_set &tokens = kit::require_kit().tokens();
        const f32 small = kit::height_of(kit::field_height::SMALL, tokens);
        const f32 regular = kit::height_of(kit::field_height::REGULAR, tokens);
        const gallery_section section(section_of("fields"), hint_of("fields"), STATES);
        state_row("title", "Text, title", [&](usize, const kit::rect &cell) {
            const kit::text_field_props props = {.role = kit::type_role::TITLE, .height = kit::field_height::REGULAR};
            (void) kit::text_field("name", mName, props, across(cell, regular));
        });
        state_row("text", "Text, value", [&](usize, const kit::rect &cell) {
            (void) kit::text_field("asset", mAsset, {}, across(cell, small));
        });
        state_row("search", "Search", [&](usize, const kit::rect &cell) {
            (void) kit::search_field("search", mSearch, {.placeholder = "Search entities"}, across(cell, regular));
        });
        const kit::search_field_props filter = {
          .placeholder = "Filter",
          .icon = {},
          .height = kit::field_height::SMALL,
        };
        state_row("filter", "Filter", [&](usize, const kit::rect &cell) {
            (void) kit::search_field("filter", mFilter, filter, across(cell, small));
        });
        state_row("number", "Number", [&](usize, const kit::rect &cell) {
            (void) kit::number_field("number", mNumber, {}, across(cell, small));
        });
        state_row("integer", "Integer", [&](usize, const kit::rect &cell) {
            (void) kit::number_field("integer", mCount, {.speed = 0.1, .minimum = 0.0}, across(cell, small));
        });
        state_row("track", "Number, Track", [&](usize, const kit::rect &cell) {
            const kit::number_field_props props = {.minimum = 0.0, .maximum = 1.0, .track = true};
            (void) kit::number_field("share", mShare, props, across(cell, small));
        });
        state_row("vector", "Vector", [&](usize, const kit::rect &cell) {
            (void) kit::vector_field("position", mPosition, {}, across(cell, small));
        });
        state_row("colour", "Colour", [&](usize, const kit::rect &cell) {
            (void) kit::colour_swatch("colour", mColour, {}, across(cell, small));
        });
        state_row("asset_slot", "Asset slot", [&](usize, const kit::rect &cell) {
            const kit::asset_slot_props props = {.thumbnail = THUMBNAIL};
            (void) kit::asset_slot("texture", mAsset, props, across(cell, small));
        });
        state_row("path", "Path", [&](usize, const kit::rect &cell) {
            (void) kit::path_field("path", mPath, {.kind = kit::path_kind::PICK_FOLDER}, across(cell, small));
        });
        state_row("unit", "Number, unit", [&](usize, const kit::rect &cell) {
            (void) kit::number_field("speed", mSpeed, {.unit = SPEED_UNIT}, across(cell, small));
        });
        state_row("unsigned", "Unsigned", [&](usize, const kit::rect &cell) {
            (void) kit::number_field("seed", mSeed, {}, across(cell, small));
        });
        state_row("angle", "Angle", [&](usize, const kit::rect &cell) {
            (void) kit::angle_field("rotation", mRotation, {}, across(cell, small));
        });
        state_row("channels", "Vector, channels", [&](usize, const kit::rect &cell) {
            (void) kit::vector_field("emission", mEmission, {.tags = kit::vector_tags::CHANNELS}, across(cell, small));
        });
        state_row("untagged", "Vector, untagged", [&](usize, const kit::rect &cell) {
            (void) kit::vector_field("scale", mScale, {.tags = kit::vector_tags::NONE}, across(cell, small));
        });
        state_row("floats", "Colour Channels", [&](usize, const kit::rect &cell) {
            (void) kit::colour_field("tint", std::span<f32>(mTint), {}, across(cell, small));
        });
        state_row("rect", "Vector, rect", [&](usize, const kit::rect &cell) {
            (void) kit::vector_field("uv", mUvRect, {.tags = kit::vector_tags::RECT}, across(cell, small));
        });
        state_row("code", "Code, ligatures", [&](usize, const kit::rect &cell) {
            (void) kit::text_field("code", mCode, {.role = kit::type_role::MONO}, across(cell, small));
        });
        state_row("enum", "Enum", [&](usize, const kit::rect &cell) {
            (void) kit::enum_field("space", mSpace, {.names = SPACES}, across(cell, small));
        });
        state_row("reference", "Reference", [&](usize, const kit::rect &cell) {
            const kit::reference_field_props props = {.icon = "entity.prefab", .display = "Cell (19)"};
            (void) kit::reference_field("target", mTarget, props, across(cell, small));
        });

        // The same slot beside a double-size preview, empty, and locked.
        const math::vec2 start = kit::layout_cursor();
        const f32 width = scaled(STATE_COLUMN);
        const f32 gap = scaled(COLUMN_GAP);
        for (usize i = 0; i < mPreviews.size(); ++i) {
            std::string &sample = mPreviews[i];
            const kit::id_scope ids(static_cast<u64>(i));
            const kit::disabled_scope off(i == 2);
            kit::asset_slot_actions actions = {.preview = true, .assigned = !sample.empty()};
            kit::asset_slot_props props = {
              .icon = "tile.texture", .placeholder = "None", .width = width, .actions = &actions,
            };
            if (!sample.empty()) {
                props.thumbnail = THUMBNAIL;
            }
            const kit::rect cell = kit::rect::at(
              start + math::vec2(static_cast<f32>(i) * (width + gap), 0.0f), math::vec2(width, 2.0f * small)
            );
            (void) kit::asset_slot("preview", sample, props, cell);
            if (actions.pick) {
                kit::open_popup("samples");
            }
            constexpr std::array<kit::list_row, 2> rows = {{{.text = "Crate"}, {.text = "Floor"}}};
            if (const auto picked = kit::popup_list("samples", rows, {.anchor = cell})) {
                sample = rows[*picked].text;
            }
        }
    }

    void widget_gallery_panel::draw_marks() {
        const f32 small = kit::height_of(kit::field_height::SMALL, kit::require_kit().tokens());
        const gallery_section section(section_of("marks"), hint_of("marks"), MARK_COLUMNS);
        sample_row("text", "Text", MARKS.size(), [&](usize index, const kit::rect &cell) {
            (void) kit::text_field("text", mAsset, {.marks = MARKS[index]}, across(cell, small));
        });
        sample_row("number", "Number", MARKS.size(), [&](usize index, const kit::rect &cell) {
            (void) kit::number_field("number", mNumber, {.marks = MARKS[index]}, across(cell, small));
        });
        sample_row("vector", "Vector", MARKS.size(), [&](usize index, const kit::rect &cell) {
            (void) kit::vector_field("size", mSize, {.marks = MARKS[index]}, across(cell, small));
        });
        sample_row("colour", "Colour", MARKS.size(), [&](usize index, const kit::rect &cell) {
            (void) kit::colour_swatch("colour", mColour, {.marks = MARKS[index]}, across(cell, small));
        });
        sample_row("enum", "Enum", MARKS.size(), [&](usize index, const kit::rect &cell) {
            (void) kit::enum_field("space", mSpace, {.names = SPACES, .marks = MARKS[index]}, across(cell, small));
        });
        sample_row("reference", "Reference", MARKS.size(), [&](usize index, const kit::rect &cell) {
            const kit::reference_field_props props = {
              .icon = "entity.prefab",
              .display = "Cell (19)",
              .marks = MARKS[index],
            };
            (void) kit::reference_field("target", mTarget, props, across(cell, small));
        });
        sample_row("dropdown", "Dropdown, field", MARKS.size(), [&](usize index, const kit::rect &cell) {
            const kit::dropdown_props props = {
              .value = "World",
              .look = kit::dropdown_look::FIELD,
              .height = kit::control_height::TINY,
              .marks = MARKS[index],
            };
            (void) kit::dropdown("dropdown", props, across(cell, small));
        });
    }

    void widget_gallery_panel::draw_passive() {
        using kit::colour_token;
        using kit::type_role;
        constexpr std::array<std::string_view, 4> NO_COLUMNS = {"", "", "", ""};
        const gallery_section section(section_of("passive"), hint_of("passive"), NO_COLUMNS);
        const std::array<kit::badge_props, 4> badges = {{
            {"4", kit::tone::PERSIST}, {"1", kit::tone::PLAY}, {"12", kit::tone::ACCENT}, {"3", kit::tone::NONE},
        }};
        sample_row("badges", "Badges", badges.size(), [&](usize index, const kit::rect &cell) {
            kit::badge(badges[index], at_left(cell, measured(badges[index])));
        });
        const std::array<kit::dot_props, 2> dots = {{
            {colour_token::PLAY, kit::metric::DOT}, {colour_token::ONLINE, kit::metric::STATUS_DOT},
        }};
        sample_row("dots", "Dots", dots.size(), [&](usize index, const kit::rect &cell) {
            kit::dot(dots[index], at_left(cell, measured(dots[index])));
        });
        sample_row("separators", "Separators", 2, [&](usize index, const kit::rect &cell) {
            const kit::separator_props props = {
              index == 0 ? kit::separator_direction::VERTICAL : kit::separator_direction::HORIZONTAL,
            };
            const math::vec2 size = measured(props);
            const kit::rect area = index == 0 ? at_left(cell, size) : across(cell, size.y);
            kit::separator(props, area);
        });
        constexpr std::array<std::pair<type_role, std::string_view>, 12> ROLES = {{
            {type_role::CAPTION, "Caption 11"}, {type_role::BODY, "Body 12"}, {type_role::CONTROL, "Control 12"},
            {type_role::HEADING, "Heading 12"}, {type_role::TITLE, "Title 13"}, {type_role::BADGE, "Badge 10"},
            {type_role::AXIS, "Axis 10"}, {type_role::MONO, "mono -> != 0.5"},
            {type_role::MONO_SMALL, "mono small 1.21 ms"}, {type_role::LOG, "log 12:02:41.118"},
            {type_role::PAGE_TITLE, "Page title 15"}, {type_role::GROUP_CAPTION, "Group caption 11"},
        }};
        for (usize first = 0; first < ROLES.size(); first += STATES.size()) {
            const kit::id_scope ids(static_cast<u64>(first));
            const usize count = std::min(ROLES.size() - first, STATES.size());
            sample_row("roles", first == 0 ? "Type roles" : "", count, [&](usize index, const kit::rect &cell) {
                const auto &[role, text] = ROLES[first + index];
                kit::label({text, role, colour_token::BODY_TEXT}, cell);
            });
        }
        const f32 row = kit::require_kit().tokens().px(kit::metric::ROW);
        state_row("progress", "Progress", [&](usize, const kit::rect &cell) {
            kit::progress({.fraction = 0.42f, .label = "42 %"}, across(cell, row));
        });
        state_row("progress_any", "Progress, indeterminate", [&](usize, const kit::rect &cell) {
            kit::progress({.label = "Exporting"}, across(cell, row));
        });
        state_row("segmented", "Segmented", [&](usize, const kit::rect &cell) {
            std::array<kit::segment_item, TOOL_ICONS.size()> items = {};
            for (usize index = 0; index < items.size(); ++index) {
                items[index] = {TOOL_ICONS[index], TOOL_NAMES[index]};
            }
            const kit::segmented_props props = {.items = items, .selected = mTool};
            const std::optional<usize> chosen = kit::segmented("tools", props, at_left(cell, measured(props)));
            if (chosen.has_value()) {
                mTool = *chosen;
            }
        });
        state_row("segmented_text", "Segmented, labels", [&](usize, const kit::rect &cell) {
            const std::array<kit::segment_item, 2> items = {{{{}, "2D"}, {{}, "3D"}}};
            const kit::segmented_props props = {.items = items, .selected = mView};
            const std::optional<usize> chosen = kit::segmented("view", props, at_left(cell, measured(props)));
            if (chosen.has_value()) {
                mView = *chosen;
            }
        });
    }

    void widget_gallery_panel::draw_icons() {
        constexpr std::array<std::string_view, 4> NO_COLUMNS = {"", "", "", ""};
        const gallery_section section(section_of("icons"), hint_of("icons"), NO_COLUMNS);
        const std::span<const std::string_view> names = kit::builtin_icon_names();
        constexpr usize PER_ROW = 16;
        for (usize first = 0; first < names.size(); first += PER_ROW) {
            const kit::id_scope ids(static_cast<u64>(first));
            kit::toolbar_strip row("row", kit::strip_size::TOOL);
            const std::string_view title = first == 0 ? "Built-in icons" : "";
            kit::label({title, kit::type_role::BODY, kit::colour_token::MUTED}, row.slot(scaled(TITLE_COLUMN)));
            const usize last = std::min(names.size(), first + PER_ROW);
            for (usize index = first; index < last; ++index) {
                const kit::icon_button_props props = {names[index], names[index]};
                const kit::rect cell = row.slot(scaled(ICON_COLUMN));
                (void) kit::icon_button(names[index], props, at_left(cell, measured(props)));
            }
        }
    }

    void widget_gallery_panel::draw_strips() {
        using kit::control_height;
        constexpr std::array<std::string_view, 4> NO_COLUMNS = {"", "", "", ""};
        const gallery_section section(section_of("strips"), hint_of("strips"), NO_COLUMNS);

        // The toolbar (MAIN), as the editor's (editor UX round 2, items 1 to 6): the transform tools, the space toggle
        // in a group of its own, Snap joined to its step, then the play group centred between the two spacers (no
        // state text beside it, no Persist pill, no Undo and Redo, 04b 3.16.12), and Layout at the end.
        {
            kit::toolbar_strip strip("toolbar", kit::strip_size::MAIN);
            {
                kit::toolbar_group toolGroup(strip, kit::group_look::SEGMENTED);
                for (usize index = 0; index < TOOLBAR_TOOLS; ++index) {
                    const kit::toggle_props props = {
                      .icon = TOOL_ICONS[index],
                      .label = TOOL_NAMES[index],
                      .on = index == mToolbarTool,
                    };
                    if (kit::toggle(TOOL_ICONS[index], props)) {
                        mToolbarTool = index;
                    }
                }
            }
            {
                // Never lit: neither space is an "on" state; the icon names the space.
                kit::toolbar_group spaceGroup(strip, kit::group_look::SEGMENTED);
                const kit::icon_button_props space = {
                  .icon = mGlobalSpace ? "space.global" : "space.local",
                  .label = mGlobalSpace ? "Global space" : "Local space",
                  .iconSize = kit::metric::ICON_XLARGE,
                };
                if (kit::icon_button("space", space)) {
                    mGlobalSpace = !mGlobalSpace;
                }
            }
            draw_snap(strip);
            (void) strip.spacer();
            {
                // Play/Pause is one toggle: shown paused (lit in the play tone), a click plays on (the pause icon,
                // off); then Stop and Step.
                kit::toolbar_group playGroup(strip, kit::group_look::SEGMENTED);
                const kit::toggle_props play = {
                  .icon = "play.pause",
                  .label = mPaused ? "Resume the game (F5)" : "Pause the game",
                  .size = kit::icon_button_size::PLAY,
                  .iconSize = kit::metric::ICON,
                  .emphasis = kit::tone::PLAY,
                  .on = mPaused,
                };
                if (kit::toggle("play", play)) {
                    mPaused = !mPaused;
                }
                const kit::icon_button_props stop = {
                  .icon = "play.stop",
                  .label = "Stop (Shift+F5)",
                  .size = kit::icon_button_size::PLAY,
                  .iconSize = kit::metric::ICON,
                };
                (void) kit::icon_button("stop", stop);
                const kit::icon_button_props step = {
                  .icon = "play.step",
                  .label = "Step one fixed update",
                  .size = kit::icon_button_size::PLAY,
                  .iconSize = kit::metric::ICON,
                };
                (void) kit::icon_button("step", step);
            }
            (void) strip.spacer();
            (void) kit::button("layout", {.label = "Layout", .detail = "Default", .dropdown = true});
        }

        // The view-options strip (SUB), as the Scene view's (editor UX round 2, item 7): icon toggles and buttons,
        // their names in tooltips, no text in the strip but the view's 2D or 3D.
        {
            using kit::icon_button_size;
            using kit::metric;
            kit::toolbar_strip strip("view_options", kit::strip_size::SUB);
            const auto view_toggle = [](std::string_view key, std::string_view icon, std::string_view name, bool on) {
                const kit::toggle_props props = {
                  .icon = icon,
                  .label = name,
                  .size = icon_button_size::SMALL,
                  .iconSize = metric::ICON,
                  .on = on,
                };
                return kit::toggle(key, props);
            };
            const kit::toggle_props view = {.label = "3D", .size = icon_button_size::SMALL, .showLabel = true};
            const kit::kit_context &drawn = kit::require_kit();
            const f32 side = kit::measure(kit::toggle_props{.size = view.size}, drawn.metrics(), drawn.tokens()).x;
            const kit::rect slot = strip.slot(side);
            const math::vec2 corner(slot.min.x, kit::centre_in(slot.min.y, slot.height(), side));
            (void) kit::toggle("2d", view, kit::rect::at(corner, math::vec2(side, side)));
            (void) view_toggle("orthographic", "view.orthographic", "Orthographic", false);
            (void) kit::button("shaded", {
              .icon = "view.shading",
              .name = "Shading: Lit",
              .height = control_height::SMALL,
              .dropdown = true,
            });
            (void) strip.spacer();
            if (view_toggle("grid", "view.grid", "Grid", mGrid)) {
                mGrid = !mGrid;
            }
            (void) view_toggle("bounds", "view.bounds", "Bounds", false);
            (void) view_toggle("physics", "view.physics", "Physics", false);
            (void) view_toggle("gizmos", "view.gizmos", "Gizmos", true);
            (void) view_toggle("info", "view.info", "Info", false);
            strip.separator();
            const kit::icon_button_props focus = {
              .icon = "view.focus",
              .label = "Focus (F)",
              .size = icon_button_size::SMALL,
              .iconSize = metric::ICON,
            };
            (void) kit::icon_button("focus", focus);
        }

        // A panel's tool row (TOOL): the filter fills the spacer.
        {
            kit::toolbar_strip strip("console_tools", kit::strip_size::TOOL);
            (void) kit::dropdown("levels", {.label = "All levels", .height = control_height::TINY});
            const kit::rect free = strip.spacer();
            const f32 height = kit::height_of(kit::field_height::SMALL, kit::require_kit().tokens());
            const kit::search_field_props filter = {
              .placeholder = "Filter",
              .icon = {},
              .height = kit::field_height::SMALL,
            };
            (void) kit::search_field("filter", mFilter, filter, across(free, height));
            if (kit::checkbox("autoscroll", {"Auto-scroll", mPinned})) {
                mPinned = !mPinned;
            }
            (void) kit::button("clear", {.label = "Clear", .height = control_height::TINY});
        }

        // The status strip, as the editor's with an agent connected (editor UX round 2, item 17): the AI port leads
        // with its dot and counts the clients; the build and the frame rate trail. No AI state, scene or pins text.
        {
            kit::status_strip status("status");
            status.segment({.text = "AI port 47820, 1 client", .dot = true});
            status.segment({.text = "Development \xc2\xb7 D3D12", .trailing = true});
            status.segment({.text = "60 fps \xc2\xb7 1.2 ms", .role = kit::type_role::MONO_SMALL, .trailing = true});
        }
    }

    void widget_gallery_panel::draw_snap(kit::toolbar_strip &strip) {
        // As the editor's (editor UX round 2, item 3): an icon-only Snap, lit in the accent while on, with the step
        // field joined to its right; the field overlaps the button by its edge, which stays the button's, and is
        // disabled while snapping is off.
        const kit::kit_context &kit = kit::require_kit();
        const kit::token_set &tokens = kit.tokens();
        const kit::button_props toggle = {
          .icon = "snap.magnet",
          .name = "Snap",
          .emphasis = mSnap ? kit::tone::ACCENT : kit::tone::NONE,
          .iconSize = kit::metric::ICON_LARGE,
          .corners = kit::corner_flags::LEFT,
        };
        const math::vec2 button = kit::measure(toggle, kit.metrics(), tokens);
        // The wider of the sample and the step as the field shows it (a 32-bit float's shortest text), so a dragged
        // step widens the field as the editor's does.
        std::array<char, 32> buffer = {};
        const std::string_view stepText = kit::format_number(static_cast<f64>(mSnapStep), -1, true, buffer);
        const f32 pad = tokens.px(kit::metric::PAD_FIELD) * 2.0f;
        const f32 field = std::max(
          kit.metrics().measure(kit::type_role::MONO, WIDGET_GALLERY_PANEL_SNAP_STEP_SAMPLE).x,
          kit.metrics().measure(kit::type_role::MONO, stepText).x
        ) + pad;
        const f32 line = tokens.px(kit::metric::LINE_WIDTH);
        const kit::rect whole = strip.place(math::vec2(button.x + field - line, button.y));
        const kit::rect buttonArea{whole.min, math::vec2(whole.min.x + button.x, whole.max.y)};
        const kit::rect fieldArea{math::vec2(buttonArea.max.x - line, whole.min.y), whole.max};
        const bool snap = mSnap;
        if (kit::button("snap", toggle, buttonArea)) {
            mSnap = !mSnap;
        }
        const kit::disabled_scope off(!snap);
        const kit::number_field_props props = {
          .minimum = WIDGET_GALLERY_PANEL_MIN_SNAP_STEP,
          .height = kit::field_height::REGULAR,
          .corners = kit::corner_flags::RIGHT,
          .joinedLeft = true,
        };
        (void) kit::number_field("snap_step", mSnapStep, props, fieldArea);
    }

    void widget_gallery_panel::draw_popups() {
        constexpr std::array<std::string_view, 5> NO_COLUMNS = {"", "", "", "", ""};
        const gallery_section section(section_of("popups"), hint_of("popups"), NO_COLUMNS);
        sample_row("openers", "Popups", NO_COLUMNS.size(), [&](usize index, const kit::rect &cell) {
            switch (index) {
                case 0:
                    sample_menu(cell);
                    break;
                case 1:
                    sample_list(cell, false);
                    break;
                case 2:
                    sample_list(cell, true);
                    break;
                case 3:
                    sample_dialog(cell);
                    break;
                default:
                    sample_context_menu(cell);
                    break;
            }
        });
        // A list with a name that cannot be chosen: as the Project Settings MSAA row shows on a GPU without 8x.
        const f32 small = kit::height_of(kit::field_height::SMALL, kit::require_kit().tokens());
        sample_row("choices", "Enum, a name disabled", 1, [&](usize, const kit::rect &cell) {
            const kit::enum_field_props props = {.names = CHOICE_NAMES, .enabled = CHOICE_ENABLED};
            (void) kit::enum_field("msaa", mChoice, props, across(cell, small));
        });
    }

    void widget_gallery_panel::draw_views() {
        constexpr std::array<std::string_view, 4> NO_COLUMNS = {"", "", "", ""};
        const gallery_section section(section_of("views"), hint_of("views"), NO_COLUMNS);
        view_title("Tree: the hierarchy, a row renamed and a drop line after Cell (1)");
        draw_tree();
        view_title("Table: the Persist pins, sorted by entity");
        draw_table();
        draw_lists();
        view_title("Grid: the assets as tiles, their type's icon where no thumbnail exists; drag one out");
        draw_grid();
        view_title("Empty state");
        const kit::rect area = kit::rect::at(
          kit::layout_cursor(),
          math::vec2(scaled(TREE_WIDTH), scaled(EMPTY_STATE_HEIGHT))
        );
        const kit::empty_state_props empty = {
          .icon = "search",
          .text = "No entities match the filter",
          .action = "Clear filter",
        };
        if (kit::empty_state("empty", empty, area)) {
            mFilter.clear();
        }
    }

    void widget_gallery_panel::draw_tree() {
        // The rows that show: the nodes outside every collapsed one, each with its parent's row (where Left goes).
        std::array<usize, TREE_SAMPLES.size()> nodes = {};
        std::array<usize, TREE_SAMPLES.size()> parents = {};
        std::array<usize, TREE_LEVELS> lastAtLevel = {};
        usize rows = 0;
        u16 hiddenBelow = TREE_LEVELS;          // the nodes deeper than this lie under a collapsed node
        for (usize node = 0; node < TREE_SAMPLES.size(); ++node) {
            const tree_sample &sample = TREE_SAMPLES[node];
            if (sample.depth > hiddenBelow) {
                continue;
            }
            hiddenBelow = TREE_LEVELS;
            parents[rows] = sample.depth == 0 ? kit::NO_VIEW_ROW : lastAtLevel[sample.depth - 1];
            lastAtLevel[sample.depth] = rows;
            nodes[rows] = node;
            ++rows;
            if (sample.hasChildren && (mTreeClosed & (1u << node)) != 0) {
                hiddenBelow = sample.depth;
            }
        }
        const auto row_of = [&](usize node) {
            for (usize row = 0; row < rows; ++row) {
                if (nodes[row] == node) {
                    return row;
                }
            }
            return kit::NO_VIEW_ROW;
        };

        // As tall as every node, and one row more: the empty area below the rows clears the selection.
        const f32 rowHeight = kit::require_kit().tokens().px(kit::metric::ROW);
        const f32 height = rowHeight * static_cast<f32>(TREE_SAMPLES.size() + 1);
        kit::tree_view tree("tree", {.rows = rows, .size = math::vec2(scaled(TREE_WIDTH), height), .dragDrop = true});
        if (const usize renamed = row_of(RENAMED_NODE); renamed != kit::NO_VIEW_ROW) {
            tree.rename(renamed, mRename, false);
        }
        if (const usize after = row_of(DROP_NODE); after != kit::NO_VIEW_ROW) {
            tree.preview_drop(after, kit::drop_place::AFTER);
        }
        while (tree.step()) {
            for (usize index = tree.first(); index < tree.last(); ++index) {
                const usize node = nodes[index];
                const tree_sample &sample = TREE_SAMPLES[node];
                tree.row(index, {
                  .name = sample.name,
                  .icon = sample.icon,
                  .count = sample.count,
                  .parent = parents[index],
                  .depth = sample.depth,
                  .hasChildren = sample.hasChildren,
                  .expanded = (mTreeClosed & (1u << node)) == 0,
                  .selected = node == mTreeSelected,
                  .heading = sample.heading,
                  .dimmed = sample.dimmed,
                  .changed = sample.changed,
                  .pinned = sample.pinned,
                  .markers = true,
                });
            }
        }
        // The sample's own selection and expansion; a drop or a rename changes nothing in it.
        const kit::tree_view_events &events = tree.events();
        if (events.select.has_value()) {
            mTreeSelected = events.select->row < rows ? nodes[events.select->row] : kit::NO_VIEW_ROW;
        }
        if (events.toggle.has_value() && events.toggle->row < rows) {
            const u32 bit = 1u << nodes[events.toggle->row];
            mTreeClosed = events.toggle->expand ? (mTreeClosed & ~bit) : (mTreeClosed | bit);
        }
    }

    void widget_gallery_panel::draw_table() {
        const kit::token_set &tokens = kit::require_kit().tokens();
        const f32 rowsHeight = tokens.px(kit::metric::TABLE_ROW) * static_cast<f32>(PIN_SAMPLES.size());
        const kit::table_view_props props = {
          .columns = WIDGET_GALLERY_PANEL_PIN_COLUMNS,
          .rows = PIN_SAMPLES.size(),
          .sort = {0, kit::sort_direction::ASCENDING},
          .size = math::vec2(scaled(TABLE_WIDTH), tokens.px(kit::metric::TABLE_HEADER) + rowsHeight),
          .selectable = true,
        };
        kit::table_view table("pins", props);

        // The rows in the header's order (a click there sorts from the next frame), ties in the samples' order.
        std::array<usize, PIN_SAMPLES.size()> order = {};
        for (usize index = 0; index < order.size(); ++index) {
            order[index] = index;
        }
        const kit::table_sort &sort = table.sort();
        if (sort.direction != kit::sort_direction::NONE && sort.column < 2) {
            const auto key = [&sort](usize index) {
                return sort.column == 0 ? PIN_SAMPLES[index].entity : PIN_SAMPLES[index].value;
            };
            const bool ascending = sort.direction == kit::sort_direction::ASCENDING;
            std::sort(order.begin(), order.end(), [&](usize left, usize right) {
                if (key(left) != key(right)) {
                    return ascending ? key(left) < key(right) : key(right) < key(left);
                }
                return left < right;
            });
        }
        while (table.step()) {
            for (usize index = table.first(); index < table.last(); ++index) {
                const pin_sample &sample = PIN_SAMPLES[order[index]];
                const bool selected = order[index] == mTableSelected;
                const kit::table_row row(table, index, {.selected = selected});
                row.text(0, sample.entity);
                row.text(1, sample.value, kit::type_role::MONO);
                const std::array<kit::text_run, 3> runs = {{
                    {sample.before, kit::colour_token::FAINT},
                    {EDIT_ARROW, kit::colour_token::BODY_TEXT},
                    {sample.after, kit::colour_token::PERSIST},
                }};
                row.runs(2, runs, kit::type_role::LOG);
                // A widget in a cell draws on the row's fill: on a selected row, in the selected family's ink.
                const kit::icon_button_props unpin = {
                  .icon = "action.remove",
                  .label = "Unpin",
                  .size = kit::icon_button_size::HEADER,
                  .iconSize = kit::metric::ICON_SMALL,
                  .iconColour = selected ? kit::colour_token::ACCENT_TEXT : kit::colour_token::BODY_TEXT,
                };
                (void) kit::icon_button("unpin", unpin, at_left(row.cell(3), measured(unpin)));
                if (row.pressed()) {
                    mTableSelected = order[index];
                }
            }
        }
    }

    void widget_gallery_panel::draw_lists() {
        const kit::token_set &tokens = kit::require_kit().tokens();
        view_title("List: the console's lines, one in every level");
        {
            const f32 height = tokens.px(kit::metric::LOG_ROW) * static_cast<f32>(LOG_SAMPLES.size());
            kit::list_view log("log", {
              .rows = LOG_SAMPLES.size(),
              .look = kit::list_look::LOG,
              .size = math::vec2(scaled(LOG_WIDTH), height),
            });
            while (log.step()) {
                for (usize index = log.first(); index < log.last(); ++index) {
                    log.line(index, LOG_SAMPLES[index]);
                }
            }
        }
        view_title("List: the undo history, the current entry selected and the undone ones faint");
        {
            const f32 height = tokens.px(kit::metric::ROW) * static_cast<f32>(HISTORY_SAMPLES.size());
            kit::list_view history("history", {
              .rows = HISTORY_SAMPLES.size(),
              .look = kit::list_look::HISTORY,
              .size = math::vec2(scaled(HISTORY_WIDTH), height),
            });
            while (history.step()) {
                for (usize index = history.first(); index < history.last(); ++index) {
                    const history_sample &sample = HISTORY_SAMPLES[index];
                    const kit::history_entry entry = {
                      .label = sample.label,
                      .detail = sample.detail,
                      .undone = index > mHistoryCurrent,
                      .current = index == mHistoryCurrent,
                    };
                    if (history.entry(index, entry)) {
                        mHistoryCurrent = index;
                    }
                }
            }
        }
    }

    void widget_gallery_panel::draw_grid() {
        const kit::grid_view_props props = {
          .tiles = TILE_SAMPLES.size(),
          .size = math::vec2(scaled(GRID_WIDTH), scaled(GRID_HEIGHT)),
          .dragSource = true,
        };
        kit::grid_view grid("assets", props);
        while (grid.step()) {
            for (usize index = grid.first(); index < grid.last(); ++index) {
                const tile_sample &sample = TILE_SAMPLES[index];
                grid.tile(index, {
                  .caption = sample.caption,
                  .icon = sample.icon,
                  .hint = sample.path,
                  .payload = sample.path,
                  .selected = index == mTileSelected,
                  .dimmed = sample.dimmed,
                });
            }
        }
        const kit::grid_view_events &events = grid.events();
        if (events.select.has_value()) {
            mTileSelected = events.select->row;
        }
    }

    void widget_gallery_panel::draw_colours() {
        constexpr std::array<std::string_view, 4> NO_COLUMNS = {"", "", "", ""};
        const gallery_section section(section_of("colours"), hint_of("colours"), NO_COLUMNS);
        const kit::token_set &tokens = kit::require_kit().tokens();
        view_title(
          "Colour picker: a swatch's popup open in place, an 8-bit colour, a float one held to 0 to 1 with its hex, "
          "and an HDR one past white, without hex, its chips at its hue"
        );
        {
            const math::vec2 top = kit::layout_cursor();
            const kit::colour_picker_props bytes = {.before = std::array<f32, 4>{0x2f, 0x4b, 0x7f, 0xff}};
            const math::vec2 size = kit::measure(bytes, false, tokens);
            {
                // The others beside the first: the layout continues under the tallest.
                const kit::layout_guard keep;
                const kit::colour_picker_props floats = {.before = std::array<f32, 4>{1.0f, 0.886f, 0.722f, 1.0f}};
                const kit::rect second = kit::rect::at(
                  math::vec2(top.x + size.x + scaled(COLUMN_GAP), top.y),
                  kit::measure(floats, true, tokens)
                );
                (void) kit::colour_picker("tint_picker", std::span<f32>(mTint), floats, second);
                const kit::colour_picker_props hdr = {
                  .hdr = true,
                  .before = std::array<f32, 4>{1.0f, 0.5f, 0.15f, 1.0f},
                };
                const kit::rect third = kit::rect::at(
                  math::vec2(second.max.x + scaled(COLUMN_GAP), top.y),
                  kit::measure(hdr, true, tokens)
                );
                (void) kit::colour_picker("glow", std::span<f32>(mGlow), hdr, third);
            }
            (void) kit::colour_picker("picked", mPicked, bytes);
        }
        view_title("Gradient stops: a status bar's fill, its stops' colours through the picker");
        (void) kit::gradient_stops("gradient", mGradient, {.width = scaled(CHART_WIDTH)});
        view_title("Sparkline: the Profiler's frame times, a hitch at 29 ms");
        kit::sparkline("frames", {
          .values = FRAME_TIMES,
          .minimum = 0.0f,
          .maximum = 33.3f,
          .label = "frame ms",
          .unit = "ms",
          .width = scaled(CHART_WIDTH),
        });
    }

    void widget_gallery_panel::draw_inspector() {
        constexpr std::array<std::string_view, 4> NO_COLUMNS = {"", "", "", ""};
        const gallery_section section(section_of("inspector"), hint_of("inspector"), NO_COLUMNS);
        const kit::token_set &tokens = kit::require_kit().tokens();
        const f32 width = scaled(INSPECTOR_WIDTH);
        const math::vec2 top = kit::layout_cursor();
        {
            // The column beside the inspector leaves the layout where it was: the inspector starts at the same top.
            const kit::layout_guard keep;
            const math::vec2 corner(top.x + width + scaled(COLUMN_GAP), top.y);
            const math::vec2 size(scaled(PICTURE_WIDTH), scaled(PICTURE_HEIGHT));
            const kit::rect picture = kit::rect::at(corner, size);
            draw_overlays(picture);
            const f32 gap = tokens.px(kit::metric::GAP_HEADER);
            const kit::button_props reveal = {.label = "Go to the pinned colour"};
            const kit::rect button = kit::rect::at(math::vec2(picture.min.x, picture.max.y + gap), measured(reveal));
            if (kit::button("reveal", reveal, button)) {
                mReveal.request("sprite", "colour");
            }
            (void) kit::tooltip("Opens Sprite, scrolls to its Colour row and lights it, as a Persist panel row does");
            // The prefab banner at its own width under the button (in the inspector it spans the entity block).
            const kit::rect below = kit::rect::at(math::vec2(picture.min.x, button.max.y + gap), size);
            kit::banner prefab("prefab", {
              .emphasis = kit::tone::PREFAB,
              .anchor = kit::overlay_anchor{below, kit::overlay_corner::TOP_LEFT, math::vec2(0.0f, 0.0f)},
            });
            prefab.span({
              .text = "Prefab",
              .icon = "entity.prefab",
              .role = kit::type_role::BODY,
              .colour = kit::colour_token::STRONG,
            });
            prefab.span({.text = "prefabs/cell", .role = kit::type_role::MONO, .colour = kit::colour_token::ACCENT});
        }
        draw_property_grid(width);
    }

    void widget_gallery_panel::draw_property_grid(f32 width) {
        using kit::pin_state;
        kit::property_grid grid("inspector", {.reveal = &mReveal, .width = width});

        // Transform: a pinned position changed by play, a rotation that can be pinned, a scale changed and not
        // pinnable; its header's pin is partial (one of its fields is pinned).
        {
            const kit::property_section_props props = {
              .title = "Transform",
              .icon = "component.transform",
              .marks = {.changedByPlay = true, .pinnable = true, .pin = pin_state::PARTIAL},
              .pinLabel = "Persist the whole transform",
              .changeLabel = "Changed by play",
            };
            kit::property_section transform(grid, "transform", props);
            if (transform.open()) {
                {
                    const kit::row_marks marks = {
                      .changedByPlay = true,
                      .persisted = true,
                      .pinnable = true,
                      .pin = pin_state::PINNED,
                    };
                    const kit::property_row row(transform, "position", {
                      .label = "Position",
                      .marks = marks,
                      .pinLabel = "Persist Position",
                      .changeLabel = "Changed by play",
                    });
                    (void) kit::vector_field("value", mPosition, {.marks = row.field_marks()});
                }
                {
                    const kit::property_row row(transform, "rotation", {
                      .label = "Rotation",
                      .marks = {.pinnable = true},
                      .pinLabel = "Persist Rotation",
                    });
                    (void) kit::angle_field("value", mRotation, {.marks = row.field_marks()});
                }
                {
                    const kit::property_row row(transform, "scale", {
                      .label = "Scale",
                      .marks = {.changedByPlay = true},
                      .changeLabel = "Changed by play",
                    });
                    (void) kit::vector_field("value", mScale, {.marks = row.field_marks()});
                }
                transform.note("Local to its parent, Board");
            }
        }

        // Sprite: the component's checkbox, every field kind, the pin's other states, a read-only row, a mixed row, a
        // matrix row of four lines and a group.
        {
            const kit::property_section_props props = {
              .title = "Sprite",
              .icon = "component.sprite",
              .checked = mSpriteEnabled,
              .checkLabel = "Enabled",
              .marks = {.pinnable = true},
              .pinLabel = "Persist the whole sprite",
            };
            kit::property_section sprite(grid, "sprite", props);
            if (sprite.check_pressed()) {
                mSpriteEnabled = !mSpriteEnabled;
            }
            if (sprite.open()) {
                {
                    const kit::property_row row(sprite, "texture", {
                      .label = "Texture",
                      .marks = {.pinnable = true},
                      .pinLabel = "Persist Texture",
                    });
                    (void) kit::asset_slot("value", mAsset, {.thumbnail = THUMBNAIL, .marks = row.field_marks()});
                }
                {
                    const kit::row_marks marks = {
                      .changedByPlay = true,
                      .persisted = true,
                      .pinnable = true,
                      .pin = pin_state::PINNED,
                    };
                    const kit::property_row row(sprite, "colour", {
                      .label = "Colour",
                      .marks = marks,
                      .pinLabel = "Persist Colour",
                      .changeLabel = "Changed by play",
                    });
                    (void) kit::colour_swatch("value", std::span<f32>(mTint), {.marks = row.field_marks()});
                }
                {
                    const kit::property_row row(sprite, "size", {
                      .label = "Size",
                      .marks = {.persisted = true, .pinnable = true, .pin = pin_state::COVERED},
                      .pinLabel = "Persisted with its entity",
                    });
                    (void) kit::vector_field("value", mSize, {.marks = row.field_marks()});
                }
                {
                    const kit::property_row row(sprite, "space", {.label = "Space", .marks = {.pinnable = true}});
                    (void) kit::enum_field("value", mSpace, {.names = SPACES, .marks = row.field_marks()});
                }
                {
                    const kit::property_row row(sprite, "emission", {.label = "Emission"});
                    const kit::vector_field_props channels = {
                      .marks = row.field_marks(),
                      .tags = kit::vector_tags::CHANNELS,
                    };
                    (void) kit::vector_field("value", mEmission, channels);
                }
                {
                    const kit::property_row row(sprite, "flip", {.label = "Flip X"});
                    if (kit::checkbox("value", {.checked = mFlip, .marks = row.field_marks()})) {
                        mFlip = !mFlip;
                    }
                }
                {
                    const kit::property_row row(sprite, "tint", {
                      .label = "Tint",
                      .hint = "Read only: the material's tint",
                      .readOnly = true,
                    });
                    (void) kit::colour_swatch("value", mColour, {.marks = row.field_marks()});
                }
                {
                    const kit::property_row row(sprite, "layer", {
                      .label = "Layer",
                      .hint = "The selected sprites' layers differ",
                      .mixed = true,
                    });
                    (void) kit::number_field("value", mCount, {.marks = row.field_marks()});
                }
                {
                    const kit::property_row row(sprite, "uv", {.label = "UV transform", .lines = 4});
                    for (u32 line = 0; line < 4; ++line) {
                        const kit::id_scope lineIds(static_cast<u64>(line));
                        const std::span<f32> values = std::span<f32>(mMatrix).subspan(line * 4, 4);
                        const kit::vector_field_props untagged = {.tags = kit::vector_tags::NONE};
                        (void) kit::vector_field("value", values, untagged, row.line(line));
                    }
                }
                {
                    const kit::property_group material(sprite, "material", {
                      .label = "Material",
                      .detail = "2 fields",
                      .marks = {.pinnable = true, .pin = pin_state::PARTIAL},
                      .pinLabel = "Persist the whole material",
                      .defaultOpen = true,
                    });
                    if (material.open()) {
                        {
                            const kit::property_row row(sprite, "material.target", {
                              .label = "Target",
                              .marks = {.persisted = true, .pinnable = true, .pin = pin_state::PINNED},
                              .pinLabel = "Persist Target",
                            });
                            const kit::reference_field_props reference = {
                              .icon = "entity.prefab",
                              .display = "Cell (19)",
                              .marks = row.field_marks(),
                            };
                            (void) kit::reference_field("value", mTarget, reference);
                        }
                        {
                            const kit::property_row row(sprite, "material.order", {
                              .label = "Order",
                              .marks = {.pinnable = true},
                              .pinLabel = "Persist Order",
                            });
                            (void) kit::number_field("value", mOrder, {.marks = row.field_marks()});
                        }
                    }
                }
            }
        }

        // CellBehaviour: collapsed until opened, its tag, its header's pin covered by its entity's; the script's
        // fields, one with a note.
        {
            const kit::property_section_props props = {
              .title = "CellBehaviour",
              .icon = "component.script",
              .tag = "Game",
              .marks = {.pinnable = true, .pin = pin_state::COVERED},
              .pinLabel = "Persisted with its entity",
              .defaultOpen = false,
            };
            kit::property_section behaviour(grid, "behaviour", props);
            if (behaviour.open()) {
                {
                    const kit::property_row row(behaviour, "mine", {.label = "Mine"});
                    if (kit::checkbox("value", {.checked = mMine, .marks = row.field_marks()})) {
                        mMine = !mMine;
                    }
                }
                {
                    kit::property_row row(behaviour, "adjacent", {
                      .label = "Adjacent",
                      .marks = {.changedByPlay = true},
                      .changeLabel = "Changed by play",
                    });
                    (void) kit::number_field("value", mAdjacent, {.width = scaled(72.0f)});
                    row.note("changed by play");
                }
                {
                    const kit::property_row row(behaviour, "seed", {.label = "Seed"});
                    (void) kit::number_field("value", mSeed);
                }
                {
                    const kit::property_row row(behaviour, "speed", {.label = "Speed"});
                    (void) kit::number_field("value", mSpeed, {.unit = SPEED_UNIT});
                }
                {
                    const kit::property_row row(behaviour, "view", {.label = "Field of view"});
                    (void) kit::angle_field("value", std::span<f32>(&mFieldOfView, 1));
                }
            }
        }
    }

    void widget_gallery_panel::draw_overlays(const kit::rect &area) {
        using kit::overlay_corner;
        (void) kit::picture("scene", {.backdrop = kit::picture_backdrop::VIEWPORT, .playBorder = true}, area);
        {
            kit::overlay_card stats("stats", {.anchor = {area, overlay_corner::TOP_LEFT, math::vec2(12.0f, 12.0f)}});
            stats.span({.text = "frame 1284 sim 21.40 s"});
            stats.span({.text = "cpu 1.21 ms", .lineBreak = true});
            stats.span({.text = "sprites 66", .lineBreak = true});
            stats.span({.text = "entities 67", .lineBreak = true});
        }
        {
            kit::overlay_card cursor("cursor", {
              .anchor = {area, overlay_corner::BOTTOM_LEFT, math::vec2(12.0f, 10.0f)},
              .look = kit::overlay_look::CHIP,
            });
            // The 2D view's chip: the point, then its zoom in muted, as the Scene view draws it (3.16.12, phase 4b).
            cursor.span({.text = "cursor -1.25, 0.75"});
            cursor.span({.text = "zoom 100 %", .colour = kit::colour_token::MUTED});
        }
        // No play banner over the picture: play shows by the picture's border alone (editor UX round 2, item 11).
    }
}
