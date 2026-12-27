#pragma once

#include "conjure/editor/kit/layout.h"
#include "conjure/editor/kit/paint.h"
#include "conjure/editor/kit/tokens.h"

#include "conjure/core/api.h"
#include "conjure/core/math.h"
#include "conjure/core/types.h"

#include <initializer_list>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// The kit's popups (docs/design/04b_editor_widget_kit.md 3.16.5): the main menu bar, menus with hover-open submenus,
// menu items, separators, context menus, a widget's popup menu, the popup list of rows, modal dialogs and the
// tooltip. They live on ImGui's popup stack and keep ImGui's behaviour: keyboard navigation, moving between the menu
// bar's menus with the pointer, hover-open submenus with ImGui's aim triangle, a click outside closing them, Escape
// closing the top one and giving the focus back to the window that had it. The kit alone draws them, from tokens:
// ImGui draws no fill, edge, text, check mark, arrow or close button of its own (3.16.7).
//
//   if (kit::menu_bar bar; bar.open()) {
//       if (kit::menu file("File", {.label = "File"}); file.open()) {
//           if (kit::menu_item("Save scene", {.label = "Save scene", .shortcut = "Ctrl+S", .enabled = canSave})) {
//               save();
//           }
//           kit::menu_separator();
//           if (kit::menu recent("Recent projects", {.label = "Recent projects"}); recent.open()) { ... }
//       }
//   }
//
// The look (the rulings of 3.16.12 for the undrawn menus and popups):
//
// - a popup is the POPUP surface, raised from the panels behind it (a dialog a `panel` one over the SHADE dim), with a
//   POPUP_LINE edge, RADIUS_GROUP corners and a soft SHADE shadow, its rows inset POPUP_PADDING; a menu grows at most
//   MENU_MAX_WIDTH wide; a popup that scrolls shows its scrollbar's grab over its fill, which is the track;
// - a row is CONTROL_TINY (22) tall with PAD_CONTROL inside, rounded RADIUS_FIELD; rows are ghosts (3.16.2): clear
//   at rest, GHOST_HOVERED under the pointer or the keyboard focus and GHOST_HELD pressed, the one state rule (S1) on
//   the popup surface; the error tone takes ERR with ALERT_HOVERED and ALERT_HELD; a disabled row draws its content in
//   DISABLED_TEXT and takes no hover;
// - a menu item reads [icon] label ... shortcut [mark]: a leading ICON column when any row of its menu has an icon,
//   the label (CONTROL, text), the shortcut right-aligned (faint at rest, the detail's colour under the pointer, as a
//   button's) or, in its place, a detail (muted at rest and under the pointer), and a trailing mark column when any
//   row has a check (check.tick in the row's text colour) or opens a submenu (chevron.down turned to point right,
//   muted). The columns a menu's rows share come from the frame before,
//   as ImGui's own menu columns do;
// - the menu bar is MENU_BAR (26) tall plus its line2 edge, on the title chrome fill, its titles ghost buttons
//   CONTROL_TINY tall with PAD_CONTROL inside, MENU_BAR_GAP apart after MENU_BAR_PADDING (3.16.3); an open title keeps
//   the hovered fill.
//
// Ids follow ImGui: a key hashes as a label in the current id stack, so a menu's popup, its title and its items share
// the ids ImGui's BeginMenu and MenuItem give the same labels (tests that activate ImGui's menu items by id address
// the kit's alike), and a popup is opened (open_popup) at the id stack level its scope is drawn at. Menu popups
// recycle ImGui's windows "###Menu_<depth>"; the other popups take ImGui's "##Popup_<id>". Measured widgets submitted
// inside a popup go at the popup's cursor, never where a layout host around the popup's opener would place them.
//
// Main thread, inside an ImGui frame and window, with a current kit context. Steady frames allocate nothing.

namespace conjure::editor::kit {

    class kit_context;
    class layout_host;

    /*-----------------------------------------------------------------------*/
    // Metrics

    /// <summary>
    /// The padding inside a tooltip, in pixels at 100 %: PAD_SEARCH (8) across, this much down.
    /// </summary>
    inline constexpr f32 TOOLTIP_PADDING_Y = 4.0f;

    /// <summary>
    /// The widest a tooltip's text runs before it wraps, in pixels at 100 % (as a menu and a popup list grow at most),
    /// and never wider than the display less the tooltip's padding.
    /// </summary>
    inline constexpr f32 TOOLTIP_MAX_WIDTH = 480.0f;

    /// <summary>
    /// How long, in seconds, the keyboard's focus rests on an item a navigation key moved it to before the item's
    /// tooltip shows (the tooltip rule, kit_context::tooltip_allowed): a deliberate dwell, past ImGui's own 0.4 s,
    /// so moving through items with the keys shows none of them.
    /// </summary>
    inline constexpr f64 KEYBOARD_TOOLTIP_DELAY = 1.0;

    /// <summary>
    /// The padding between a popup's edge and its rows (menus, context menus, popup lists), in pixels at 100 %.
    /// </summary>
    inline constexpr f32 POPUP_PADDING = 4.0f;

    /// <summary>
    /// How far a popup's shadow reaches beyond its edge, in pixels at 100 %: SHADE, deepest at the edge.
    /// </summary>
    inline constexpr f32 POPUP_SHADOW = 8.0f;

    /// <summary>
    /// The space above and below a menu separator's line, in pixels at 100 %.
    /// </summary>
    inline constexpr f32 MENU_SEPARATOR_SPACE = 4.0f;

    /// <summary>
    /// The gap between a menu item's label and its shortcut, in pixels at 100 %.
    /// </summary>
    inline constexpr f32 MENU_SHORTCUT_GAP = 16.0f;

    /// <summary>
    /// The menu bar's padding before its first title, in pixels at 100 % (the mockup's 0 6, 3.16.3).
    /// </summary>
    inline constexpr f32 MENU_BAR_PADDING = 6.0f;

    /// <summary>
    /// The gap between the menu bar's titles, in pixels at 100 % (3.16.3).
    /// </summary>
    inline constexpr f32 MENU_BAR_GAP = 2.0f;

    /// <summary>
    /// A dialog's padding around its body and button row, in pixels at 100 %.
    /// </summary>
    inline constexpr f32 DIALOG_PADDING = 12.0f;

    /// <summary>
    /// The least width of a dialog, in pixels at 100 %: it grows with its content from there.
    /// </summary>
    inline constexpr f32 DIALOG_MIN_WIDTH = 360.0f;

    /// <summary>
    /// The widest a dialog grows with its content, padding included, as a share of the main viewport's work area (its
    /// body is that less DIALOG_PADDING at both sides, dialog_body_span_of): three quarters leaves the dimmed editor
    /// showing at both sides, so a wide dialog still reads as one over the editor rather than as a window of its own,
    /// and at 1280 px its body still holds a compiler message and its location (about 110 cells of the LOG font at
    /// 100 %). Content wider than the body is cut (a list's lines end in an ellipsis and show whole in a tooltip).
    /// </summary>
    inline constexpr f32 DIALOG_MAX_SHARE = 0.75f;

    /// <summary>
    /// The widest a popup list grows, in pixels at 100 %: longer rows end in an ellipsis.
    /// </summary>
    inline constexpr f32 POPUP_LIST_MAX_WIDTH = 480.0f;

    /// <summary>
    /// The widest a menu grows (a bar's menu, a submenu, a context menu, a popup menu unless its opener is wider), in
    /// pixels at 100 %, as a popup list: a longer row's label ends in an ellipsis and its shortcut keeps its width.
    /// </summary>
    inline constexpr f32 MENU_MAX_WIDTH = 480.0f;

    /// <summary>
    /// How many rows a popup list shows before it scrolls.
    /// </summary>
    inline constexpr usize POPUP_LIST_VISIBLE_ROWS = 12;

    /// <summary>
    /// A popup constant (the values above, given at 100 %) in pixels at the tokens' scale, rounded to whole pixels.
    /// </summary>
    [[nodiscard]] CONJURE_API f32 popup_px(f32 base, const token_set &tokens) noexcept;

    /// <summary>
    /// The widths a dialog's body may take, in pixels: 'least' that of a dialog at its least width, 'most' that of a
    /// dialog DIALOG_MAX_SHARE of the work area wide, never below 'least'.
    /// </summary>
    struct dialog_body_span {
        f32 least = 0.0f;
        f32 most = 0.0f;

        [[nodiscard]] bool operator==(const dialog_body_span &) const = default;
    };

    /// <summary>
    /// The widths the body of a dialog may take in a work area 'workWidth' wide: from that of the dialog at its least
    /// width 'minWidth' (at 100 %, as dialog_props::minWidth) to that of the dialog at DIALOG_MAX_SHARE of the work
    /// area, each less DIALOG_PADDING at both sides at the tokens' scale. A body sized from its content within them (a
    /// list from its widest line) sizes the dialog, which grows and narrows with it. Pure.
    /// </summary>
    [[nodiscard]] CONJURE_API dialog_body_span dialog_body_span_of(
      f32 minWidth,
      f32 workWidth,
      const token_set &tokens
    ) noexcept;

    /// <summary>
    /// dialog_body_span_of in the current kit context's main viewport's work area; zero without a current context.
    /// </summary>
    [[nodiscard]] CONJURE_API dialog_body_span dialog_body_span_of(f32 minWidth);

    /// <summary>
    /// The menu bar's height: MENU_BAR plus its LINE_WIDTH edge below (27 at 100 %, 3.16.3).
    /// </summary>
    [[nodiscard]] CONJURE_API f32 menu_bar_height(const token_set &tokens) noexcept;

    /*-----------------------------------------------------------------------*/
    // Menu rows (pure)

    /// <summary>
    /// The optional columns every row of a menu shares: a leading icon column when any row has an icon, and a trailing
    /// mark column when any row shows a check or opens a submenu.
    /// </summary>
    struct menu_columns {
        bool icon = false;
        bool mark = false;

        [[nodiscard]] bool operator==(const menu_columns &) const = default;
    };

    /// <summary>
    /// Where the parts of a menu row land: each an empty rectangle when the row has no such part.
    /// </summary>
    struct menu_row_parts {
        rect icon = {};             // the ICON square, centred in its column
        rect label = {};            // from after the icon column to before the shortcut (or the mark column)
        rect shortcut = {};         // the shortcut's measured width, right-aligned before the mark column
        rect mark = {};             // the mark column (ICON_SMALL wide), at the row's end inside its padding

        [[nodiscard]] bool operator==(const menu_row_parts &) const = default;
    };

    /// <summary>
    /// A menu row's natural width: PAD_CONTROL, the icon column (ICON and GAP_ROW) when 'columns' has it, the label,
    /// MENU_SHORTCUT_GAP and the shortcut when there is one, the mark column (GAP_ROW and ICON_SMALL) when 'columns'
    /// has it, and PAD_CONTROL. Pure.
    /// </summary>
    [[nodiscard]] CONJURE_API f32 menu_row_width(
      f32 labelWidth,
      f32 shortcutWidth,
      const menu_columns &columns,
      const token_set &tokens
    ) noexcept;

    /// <summary>
    /// Places a menu row's parts in 'row' (menu_row_parts). A row narrower than its natural width gives the label
    /// what is left, which an ellipsis then ends. Pure.
    /// </summary>
    [[nodiscard]] CONJURE_API menu_row_parts arrange_menu_row(
      const rect &row,
      f32 shortcutWidth,
      const menu_columns &columns,
      const token_set &tokens
    ) noexcept;

    /*-----------------------------------------------------------------------*/
    // The menu bar

    /// <summary>
    /// The main menu bar: ImGui's main menu bar window ("##MainMenuBar") across the top of the main viewport, its
    /// menus on ImGui's menu layer, so Left and Right in an open menu close it and move the keyboard to the title
    /// beside (Down opens that one), as ImGui's own menu bar does. It is menu_bar_height() tall, the title chrome fill
    /// (fill_token::TITLE) over MENU_BAR with a line2 edge below, and records itself as a CONTAINER keyed "menu_bar".
    /// Submit it before the bars that go under it (viewport_bar TOP). Cannot be copied or moved.
    /// </summary>
    class CONJURE_API menu_bar final {
        private:
            kit_context *mKit = nullptr;
            layout_host *mHost = nullptr;
            bool mOpen = false;

        public:
            /// <summary>
            /// Opens the bar's window and its menu layer.
            /// </summary>
            menu_bar();

            /// <summary>
            /// Closes the menu layer and the window when they opened.
            /// </summary>
            ~menu_bar();

            menu_bar(const menu_bar &) = delete;
            menu_bar &operator=(const menu_bar &) = delete;
            menu_bar(menu_bar &&) = delete;
            menu_bar &operator=(menu_bar &&) = delete;

        public:
            /// <summary>
            /// True when the bar is shown this frame: submit its menus then.
            /// </summary>
            [[nodiscard]] bool open() const noexcept {
                return mOpen;
            }
    };

    /*-----------------------------------------------------------------------*/
    // Menus

    /// <summary>
    /// A menu: its title in a menu bar, or its row in a menu or popup (a submenu).
    /// </summary>
    struct menu_props {
        std::string_view label = {};
        std::string_view icon = {};             // a submenu row's leading icon (a bar title draws none)
        bool enabled = true;                    // false: drawn disabled, never opens, and closes when it was open
        bool split = false;                     // submenu only: the name chooses, the arrow opens actions
    };

    /// <summary>
    /// A menu bar title's size: the label (CONTROL) with PAD_CONTROL on each side, by CONTROL_TINY. Pure.
    /// </summary>
    [[nodiscard]] CONJURE_API math::vec2 measure(
      const menu_props &props,
      const text_metrics &metrics,
      const token_set &tokens
    );

    /// <summary>
    /// A menu, ImGui's BeginMenu drawn by the kit. In a menu bar its title is a ghost button that opens the menu below
    /// it on a click (or Enter, or Down while the keyboard is on the title), and, once one menu of the bar is open,
    /// whenever the pointer moves onto it. In a menu its row opens the submenu beside it when the pointer rests on it
    /// (ImGui's aim triangle keeps the submenu open while the pointer moves towards it), on a click, Enter or Right;
    /// Left closes it again. Its key hashes as a label in the current id stack and is the id of both the title and the
    /// popup (as ImGui's BeginMenu gives a label). A menu submitted twice in a frame with one key appends to the first.
    /// The title or row is recorded as a MENU with its key and label. Cannot be copied or moved.
    /// </summary>
    class CONJURE_API menu final {
        private:
            kit_context *mKit = nullptr;
            layout_host *mHost = nullptr;
            bool mOpen = false;
            bool mChosen = false;

        public:
            /// <summary>
            /// Submits the title (or row) and, when the menu is open, begins its popup: submit its items then.
            /// </summary>
            menu(std::string_view key, const menu_props &props);

            /// <summary>
            /// Ends the popup when it was begun (Left on a submenu without a target closes it, as ImGui's EndMenu).
            /// </summary>
            ~menu();

            menu(const menu &) = delete;
            menu &operator=(const menu &) = delete;
            menu(menu &&) = delete;
            menu &operator=(menu &&) = delete;

        public:
            /// <summary>
            /// True when the menu's popup is open and begun this frame.
            /// </summary>
            [[nodiscard]] bool open() const noexcept {
                return mOpen;
            }

            /// <summary>
            /// True on a split submenu when the name was clicked or activated with Enter. Right opens the actions.
            /// </summary>
            [[nodiscard]] bool chosen() const noexcept {
                return mChosen;
            }
    };

    /// <summary>
    /// A menu item: an optional leading icon, the label, a shortcut hint or a detail, and a check mark.
    /// </summary>
    struct menu_item_props {
        std::string_view label = {};
        std::string_view shortcut = {};         // shown only ("Ctrl+S"); the caller binds the key itself
        std::string_view detail = {};           // what tells the row apart (a recent project's folder), in the
                                                // shortcut's column: muted, never faint; a row shows one of the two
        std::string_view icon = {};             // an icon name of the kit's registry; empty: none
        tone emphasis = tone::NONE;             // ERR (or WARNING): a row in the error tone, a destructive action
        bool checked = false;                   // a check.tick in the mark column
        bool enabled = true;                    // false: drawn disabled, never pressed (inside a disabled_scope too)
        std::optional<bool> expanded = {};       // group heading with a leading chevron, toggled in place
        bool nested = false;                    // indent a child under an expanded heading
        bool suggested = false;                 // match accepted by Enter from a search field
    };

    /// <summary>
    /// A menu item's natural size: menu_row_width with its own columns (an icon column when it has an icon, a mark
    /// column when checked) and its shortcut, or its detail without one, by CONTROL_TINY. Pure.
    /// </summary>
    [[nodiscard]] CONJURE_API math::vec2 measure(
      const menu_item_props &props,
      const text_metrics &metrics,
      const token_set &tokens
    );

    /// <summary>
    /// A menu item, ImGui's MenuItem drawn by the kit (widget_kind::MENU_ITEM, its label recorded). It presses when the
    /// mouse button is released over it, wherever it went down (a press on a title, dragged to an item, chooses it),
    /// and on Enter or Space while it has the keyboard focus; the pointer moves the keyboard focus to it. A press
    /// closes the popup unless ImGuiItemFlags_AutoClosePopups is off or the row is a group heading. On a heading
    /// Right also presses when collapsed and Left when expanded. The caller toggles the group on a press.
    /// A disabled item takes no hover and never presses, not even through ImGui::ActivateItemByID. In a menu bar it is
    /// a title without a shortcut, its check shown as the open look. A shortcut and a detail together assert (the
    /// shortcut shows in a build without asserts). Returns whether it was pressed this frame.
    /// </summary>
    [[nodiscard]] CONJURE_API bool menu_item(std::string_view key, const menu_item_props &props);

    /// <summary>
    /// Call just before 'count' consecutive results in a popup menu. Returns the index to highlight and accept from
    /// the search field: the visible row under the pointer, or zero for the best match when no row has the pointer.
    /// </summary>
    [[nodiscard]] CONJURE_API usize menu_search_index(usize count);

    /// <summary>
    /// A separator between groups of a menu's items (widget_kind::SEPARATOR): a POPUP_LINE line across the rows'
    /// width with MENU_SEPARATOR_SPACE above and below. In a menu bar, the vertical .sep between titles.
    /// </summary>
    CONJURE_API void menu_separator();

    /*-----------------------------------------------------------------------*/
    // Opening popups

    /// <summary>
    /// The id a popup of this key gets in the current id stack (as widget_id); 0 for an empty key.
    /// </summary>
    [[nodiscard]] CONJURE_API u32 popup_id(std::string_view key);

    /// <summary>
    /// Opens the popup of this key (a popup_menu, popup_list or modal_dialog) at the current level of the popup stack:
    /// call it where its scope is drawn (the same id stack and popup level), in the frame its opener was pressed. A
    /// popup open already stays as it is. Nothing for an empty key.
    /// </summary>
    CONJURE_API void open_popup(std::string_view key);

    /// <summary>
    /// True while the popup of this key is open at the current level of the popup stack.
    /// </summary>
    [[nodiscard]] CONJURE_API bool is_popup_open(std::string_view key);

    /// <summary>
    /// True while any popup, menu or modal dialog is open, at any level. Opening another at the lowest level would
    /// close it. False without a current ImGui context.
    /// </summary>
    [[nodiscard]] CONJURE_API bool any_popup_open() noexcept;

    /// <summary>
    /// True while a modal dialog is open, whoever opened it: something waits for an answer. False without a current
    /// ImGui context.
    /// </summary>
    [[nodiscard]] CONJURE_API bool any_modal_open() noexcept;

    /// <summary>
    /// Closes the popup of this key when it is open at the current level of the popup stack (where its scope is drawn,
    /// as open_popup), with the popups opened from it; the focus goes back to the window under it. Nothing for an empty
    /// key or a popup that is not open there. For a popup whose opener can no longer act (an opener disabled while its
    /// popup is up).
    /// </summary>
    CONJURE_API void close_popup(std::string_view key);

    /// <summary>
    /// Closes the popup being drawn (and the menus it opened from); nothing outside a popup.
    /// </summary>
    CONJURE_API void close_current_popup();

    /*-----------------------------------------------------------------------*/
    // Popup menus and context menus

    /// <summary>
    /// Where a popup opened by a widget goes: below 'anchor' (above it when there is no room below), at least as wide.
    /// </summary>
    struct popup_menu_props {
        std::optional<rect> anchor = std::nullopt;     // the opener's rectangle; nullopt: the item submitted last
        bool openerWidth = true;                       // at least as wide as the anchor (a dropdown's menu); false
                                                       // sizes it by its contents alone (a swatch's colour picker,
                                                       // which a wide swatch would leave half empty)
        bool alignRight = false;                      // line up right edges below the opener where it fits
        bool keepSide = false;                        // scroll on the opening side as groups expand or collapse
    };

    /// <summary>
    /// A popup of menu items opened by a widget (a dropdown's menu): open_popup(key) in the frame the widget is
    /// pressed, then this scope each frame. It is the menu look, sized from its items, at least as wide as its anchor
    /// (unless openerWidth is false) and at most MENU_MAX_WIDTH (or the anchor's width), and closes on a press of one
    /// of its items, Escape or a click outside. Cannot be copied or moved.
    /// </summary>
    class CONJURE_API popup_menu final {
        private:
            kit_context *mKit = nullptr;
            layout_host *mHost = nullptr;
            bool mOpen = false;

        public:
            /// <summary>
            /// Begins the popup of this key when it is open.
            /// </summary>
            popup_menu(std::string_view key, const popup_menu_props &props = {});

            /// <summary>
            /// Ends the popup when it was begun.
            /// </summary>
            ~popup_menu();

            popup_menu(const popup_menu &) = delete;
            popup_menu &operator=(const popup_menu &) = delete;
            popup_menu(popup_menu &&) = delete;
            popup_menu &operator=(popup_menu &&) = delete;

        public:
            /// <summary>
            /// True when the popup is open and begun this frame: submit its items then.
            /// </summary>
            [[nodiscard]] bool open() const noexcept {
                return mOpen;
            }
    };

    /// <summary>
    /// What a right click opens a context menu on.
    /// </summary>
    enum class context_target : u8 {
        ITEM = 0,           // the item submitted last (ImGui's BeginPopupContextItem)
        WINDOW,             // the current window (ImGui's BeginPopupContextWindow)
        NONE                // nothing: open_popup() with the menu's key opens it (a property row's menu_requested())
    };

    /// <summary>
    /// "item", "window", "none"; "" outside the enumeration.
    /// </summary>
    [[nodiscard]] CONJURE_API std::string_view to_string(context_target target) noexcept;

    /// <summary>
    /// A context menu's target, and for a window whether a right click on one of its items opens it too.
    /// </summary>
    struct context_menu_props {
        context_target target = context_target::ITEM;
        bool overItems = false;     // WINDOW: open on a right click over an item as well (false: an item's own
                                    // context menu takes those clicks)
    };

    /// <summary>
    /// A context menu: opened by the right mouse button released over its target, at the pointer, in the menu look
    /// with menu items inside; it closes on a press of one of its items, Escape or a click outside. Its key names its
    /// popup; an empty key takes the id of the item submitted last (ITEM) or "window_context" (WINDOW), as ImGui does.
    /// Without a target (NONE) it looks for no click: whoever saw one opens it with open_popup(key).
    /// Cannot be copied or moved.
    /// </summary>
    class CONJURE_API context_menu final {
        private:
            kit_context *mKit = nullptr;
            layout_host *mHost = nullptr;
            bool mOpen = false;

        public:
            /// <summary>
            /// Opens the menu on a right click over its target and begins it while it is open.
            /// </summary>
            explicit context_menu(std::string_view key = {}, const context_menu_props &props = {});

            /// <summary>
            /// Ends the popup when it was begun.
            /// </summary>
            ~context_menu();

            context_menu(const context_menu &) = delete;
            context_menu &operator=(const context_menu &) = delete;
            context_menu(context_menu &&) = delete;
            context_menu &operator=(context_menu &&) = delete;

        public:
            /// <summary>
            /// True when the menu is open and begun this frame: submit its items then.
            /// </summary>
            [[nodiscard]] bool open() const noexcept {
                return mOpen;
            }
    };

    /*-----------------------------------------------------------------------*/
    // Popup lists

    /// <summary>
    /// One row of a popup list: an optional leading icon, its text (BODY, text) and a detail after it (a value in
    /// MONO, muted, by default; a note in BODY, faint, for a row whose target is gone). A row not enabled is drawn
    /// disabled and can never be chosen.
    /// </summary>
    struct list_row {
        std::string_view text = {};
        std::string_view detail = {};
        std::string_view icon = {};
        type_role detailRole = type_role::MONO;
        colour_token detailColour = colour_token::MUTED;
        bool enabled = true;                            // false: drawn disabled (DISABLED_TEXT, its detail too), no
                                                        // hover, never chosen by a click, Enter or ImGui's activation
        tone emphasis = tone::NONE;                     // ERR: a choice that removes something
    };

    /// <summary>
    /// Keep one per searchable popup. Its rows stay fixed for one opening. The list clears the text on
    /// opening, measures once, and keeps the original row indices for the life of each query.
    /// </summary>
    struct popup_list_search {
        std::string text = {};
        std::vector<usize> matches = {};
        std::optional<usize> firstEnabled = std::nullopt;
        math::vec2 size = {};
    };

    /// <summary>
    /// Where a popup list goes, what it shows without rows, and the row of the opener's current value.
    /// </summary>
    struct popup_list_props {
        std::optional<rect> anchor = std::nullopt;     // the opener's rectangle; nullopt: the item submitted last
        std::string_view empty = {};                    // the one line shown without rows (BODY, muted)
        f32 maxWidth = POPUP_LIST_MAX_WIDTH;            // at 100 %
        usize visibleRows = POPUP_LIST_VISIBLE_ROWS;    // rows shown before it scrolls (at least 1)
        std::optional<usize> selected = std::nullopt;  // the current value's row (an enum field's): drawn selected, and
                                                        // the list opens on it; nullopt or past the rows: none
        popup_list_search *search = nullptr;    // live search of text and detail, cleared and focused on open
        bool keepFirst = false;                 // search always includes row zero (a picker's None)
    };

    /// <summary>
    /// Where the parts of a popup list row land: each an empty rectangle when the row has no such part.
    /// </summary>
    struct list_row_parts {
        rect icon = {};
        rect text = {};
        rect detail = {};

        [[nodiscard]] bool operator==(const list_row_parts &) const = default;
    };

    /// <summary>
    /// A popup list row's natural size: PAD_CONTROL, the icon (ICON and GAP_ROW) when it has one, the text, then
    /// MENU_SHORTCUT_GAP and the detail when it has one, and PAD_CONTROL, by ROW. Pure.
    /// </summary>
    [[nodiscard]] CONJURE_API math::vec2 measure(
      const list_row &row,
      const text_metrics &metrics,
      const token_set &tokens
    );

    /// <summary>
    /// Places a popup list row's parts in 'area': the detail keeps its measured width up to half the space the text
    /// and the detail share, the text takes the rest; both end in an ellipsis where they do not fit. Pure.
    /// </summary>
    [[nodiscard]] CONJURE_API list_row_parts arrange_list_row(
      const list_row &row,
      const rect &area,
      const text_metrics &metrics,
      const token_set &tokens
    );

    /// <summary>
    /// A popup list's window size: the widest row (or the empty line) and POPUP_PADDING on each side, plus
    /// 'scrollbarWidth' when the rows scroll, rounded up to a whole pixel, at least 'anchorWidth' (rounded up) and at
    /// most maxWidth at the tokens' scale (when that is less than the anchor, the anchor's width); by the visible rows
    /// (at least one row's height for the empty line) and POPUP_PADDING above and below. Pure.
    /// </summary>
    [[nodiscard]] CONJURE_API math::vec2 popup_list_size(
      std::span<const list_row> rows,
      const popup_list_props &props,
      f32 anchorWidth,
      f32 scrollbarWidth,
      const text_metrics &metrics,
      const token_set &tokens
    );

    /// <summary>
    /// A list of rows in a popup opened by a widget (the console's level list, later the pickers):
    /// open_popup(key) in the frame the widget is pressed, then this each frame. It opens below its anchor (above when
    /// there is no room), takes the keyboard focus on its first row (or on props.selected's, scrolled into view, a
    /// selected row: ACCENT_SOFT, its steps, everything on it in ACCENT_TEXT), moves it with Up and Down (scrolling to
    /// it), and scrolls with the wheel past props.visibleRows. A row is chosen by a click, or by Enter on the row that
    /// has the focus (also when the focus was set by the pointer, without the keyboard cursor showing); choosing one
    /// closes the list. A row not enabled (list_row::enabled) is drawn disabled, takes no hover or focus and is never
    /// chosen: without props.selected the keyboard starts on the first enabled row. While props.selected's row is
    /// disabled, the keyboard starts on the enabled row nearest it (the one before it when two are as near), scrolled
    /// into view, so Enter right after opening chooses that row. The disabled selected row, drawn without the selected
    /// look, is in view beside it while the two are less than half props.visibleRows apart; farther apart, only the
    /// keyboard's row is sure to be in view.
    /// Escape or a click outside closes it without a choice, and the focus goes back to the window that had it, on
    /// the opener. Rows are ghost LIST_ROW items keyed "row" under their index; only the visible ones are submitted
    /// (ImGui's list clipper). Search takes initial focus above the scrollable rows. Enter with a query
    /// chooses the first enabled match after any pinned row. Returns the original, unfiltered index.
    /// </summary>
    [[nodiscard]] CONJURE_API std::optional<usize> popup_list(
      std::string_view key,
      std::span<const list_row> rows,
      const popup_list_props &props = {}
    );

    /*-----------------------------------------------------------------------*/
    // Modal dialogs

    /// <summary>
    /// A prompt marks an irreversible action or unsafe code with a warning and a failure with a red sign.
    /// </summary>
    enum class prompt_sign : u8 {
        NONE = 0,
        WARNING,
        FAILURE
    };

    /// <summary>
    /// A compact size for a prompt. Counts in 1024s, with labels such as 100 MB and 5.2 GB.
    /// </summary>
    [[nodiscard]] CONJURE_API std::string prompt_size(u64 bytes);

    /// <summary>
    /// A byte range in one UTF-8 prompt sentence. Start and end on character boundaries.
    /// </summary>
    struct prompt_span {
        usize start = 0;
        usize length = 0;
    };

    /// <summary>
    /// A fact in a prompt. A path or name on its own has no label.
    /// </summary>
    struct prompt_fact {
        std::string_view label = {};
        std::string_view value = {};
        bool folder = false;
    };

    /// <summary>
    /// A heading inside a prompt-style panel, drawn the same way as a modal headline.
    /// </summary>
    CONJURE_API void prompt_heading(std::string_view key, std::string_view text);

    /// <summary>
    /// A sunken group of facts, wrapping long paths inside the prompt.
    /// </summary>
    CONJURE_API void prompt_facts(std::initializer_list<prompt_fact> values);

    /// <summary>
    /// Starts a labelled prompt row. Only the first row keeps the normal gap above it.
    /// </summary>
    CONJURE_API void prompt_form_row(std::string_view name, bool first);

    /// <summary>
    /// A dialog's title and least width.
    /// </summary>
    struct dialog_props {
        std::string_view title = {};
        f32 minWidth = DIALOG_MIN_WIDTH;        // at 100 %
        std::string_view note = {};             // one quiet line under the body, BODY in MUTED. buttons() draws it, so
                                                // its text has to live until then
        bool prompt = false;                    // headline in the body instead of a title bar
    };

    /// <summary>
    /// The buttons of a dialog's row, right-aligned in this order: the default (PRIMARY), an alternative and the cancel
    /// button (FRAMED). An empty label leaves its button out.
    /// </summary>
    struct dialog_buttons {
        std::string_view confirm = {};          // the default button ("Save"), which Enter presses
        std::string_view alternative = {};      // a third choice ("Discard")
        std::string_view cancel = {};           // "Cancel", which Escape presses
        bool confirmEnabled = true;             // false: the default button is disabled and Enter does nothing
        bool destructive = false;               // the default button destroys something ("Close and delete"): only
                                                // its press confirms, Enter does nothing (Escape still cancels), and
                                                // the keyboard starts on Cancel
        bool alternativeLeft = false;           // another way out, such as changing the limit
        bool focusConfirm = false;              // prefer this to the scrolling body when safe
        bool primaryAlternative = false;        // put a safe primary action before a destructive confirmation
    };

    /// <summary>
    /// What a dialog's button row reported this frame.
    /// </summary>
    enum class dialog_choice : u8 {
        NONE = 0,
        CONFIRM,
        ALTERNATIVE,
        CANCEL
    };

    /// <summary>
    /// "none", "confirm", "alternative", "cancel"; "" outside the enumeration.
    /// </summary>
    [[nodiscard]] CONJURE_API std::string_view to_string(dialog_choice choice) noexcept;

    /// <summary>
    /// A dialog's button row's natural size: its buttons (REGULAR, as kit::button measures them) GAP_ROW apart, by
    /// CONTROL_HEIGHT; zero for a row without buttons. Pure.
    /// </summary>
    [[nodiscard]] CONJURE_API math::vec2 measure(
      const dialog_buttons &buttons,
      const text_metrics &metrics,
      const token_set &tokens
    );

    /// <summary>
    /// A modal dialog on ImGui's popup stack: open_popup(key), then this scope each frame. It dims what is behind it
    /// (ImGui's modal dim, the PRIMITIVE ModalWindowDimBg, in SHADE), opens centred on the main viewport and sizes
    /// itself from its content, at least props.minWidth wide; it narrows again when its content does. The kit draws
    /// all of it: the `panel` surface with a POPUP_LINE edge and the shadow, the title row (HEADER tall, `head`, the
    /// title in HEADING strong, a line2 below; it is ImGui's title bar, in which ImGui draws nothing and has no button;
    /// recorded as a DIALOG under the dialog's key with its title), DIALOG_PADDING around the body, which the caller
    /// submits at the cursor, and the button row (buttons()). A dialog taller than ImGui lets a popup grow (the main
    /// viewport's work area) scrolls its body and button row under the title row, with the wheel, the keyboard or its
    /// scrollbar. Nothing but the dialog takes the pointer or the keyboard while it is open. The caller closes it
    /// (close()); the focus then goes back to the window that had it. Cannot be copied or moved.
    /// </summary>
    class CONJURE_API modal_dialog final {
        private:
            kit_context *mKit = nullptr;
            layout_host *mHost = nullptr;
            u32 mId = 0;
            f32 mBodyTop = 0.0f;            // where the body starts, below the title row
            bool mOpen = false;
            bool mAppearing = false;
            bool mTopmostBefore = true;     // nothing was open above it when the last frame ended
            bool mPrompt = false;
            bool mWarning = false;
            bool mForm = false;
            bool mChoice = false;
            bool mFileList = false;
            std::string mPromptKey = {};
            std::string_view mNote = {};    // dialog_props::note, which buttons() draws

        public:
            /// <summary>
            /// Opens a prompt without a title bar, ready for headline() or message().
            /// </summary>
            explicit modal_dialog(std::string_view key);

            /// <summary>
            /// Begins the dialog of this key when it is open, with its title row.
            /// </summary>
            modal_dialog(std::string_view key, const dialog_props &props);

            /// <summary>
            /// Ends the dialog when it was begun, after DIALOG_PADDING below the last item.
            /// </summary>
            ~modal_dialog();

            modal_dialog(const modal_dialog &) = delete;
            modal_dialog &operator=(const modal_dialog &) = delete;
            modal_dialog(modal_dialog &&) = delete;
            modal_dialog &operator=(modal_dialog &&) = delete;

        public:
            /// <summary>
            /// True when the dialog is open and begun this frame: submit its body and buttons() then.
            /// </summary>
            [[nodiscard]] bool open() const noexcept {
                return mOpen;
            }

            /// <summary>
            /// True in the frame the dialog appears (to give its first field the keyboard focus).
            /// </summary>
            [[nodiscard]] bool appearing() const noexcept {
                return mAppearing;
            }

            /// <summary>
            /// The dialog's note as the body's last line, when it has one, and the button row, DIALOG_PADDING below
            /// the body: kit buttons keyed "confirm", "alternative" and "cancel".
            /// Returns the button pressed, or CONFIRM on Enter (when the default button is enabled and not
            /// destructive) and CANCEL on Escape, as long as the dialog has the keyboard and nothing was open above it
            /// when the frame began:
            /// Enter on another item the keyboard focused (a button of the row or of the body) presses that one
            /// instead, Enter or Escape that a field being edited takes ends the edit (Enter commits it and then
            /// confirms; Escape only cancels the edit), and the key that opened the dialog or closed a popup above it
            /// does nothing more. NONE when nothing happened.
            /// The dialog stays open: the caller closes it once it acted on the choice.
            /// </summary>
            [[nodiscard]] dialog_choice buttons(const dialog_buttons &row);

            /// <summary>
            /// A prompt's short name with an optional icon in its colour before it. 'guarded' keeps Enter from pressing
            /// the default button.
            /// </summary>
            void title(std::string_view text, std::string_view icon, colour_token colour, bool guarded = false);

            /// <summary>
            /// The action and optional consequence. A folder named in either sentence is marked inline.
            /// </summary>
            void headline(
              std::string_view text,
              std::string_view line = {},
              prompt_sign sign = prompt_sign::NONE,
              prompt_span folder = {},
              prompt_span lineFolder = {}
            );

            /// <summary>
            /// A question or message with an optional subject to emphasise.
            /// </summary>
            void message(std::string_view text, prompt_span subject = {});

            /// <summary>
            /// Centred values in a sunken strip. Long facts wrap to keep the whole value visible.
            /// </summary>
            void facts(std::initializer_list<prompt_fact> values);

            /// <summary>
            /// One inset of labelled facts with the values aligned and continuations in the value column.
            /// </summary>
            void fact_table(std::initializer_list<prompt_fact> values);

            /// <summary>
            /// Show skipped names and reasons together, outside any folded list. The action remains available.
            /// </summary>
            void skipped(std::string_view heading, std::span<const prompt_fact> reasons);

            /// <summary>
            /// A labelled row. The next field takes the rest of the line.
            /// </summary>
            void form_row(std::string_view label);

            /// <summary>
            /// The one optional check above the buttons. Its explanation appears on hover.
            /// </summary>
            void choice(std::string_view key, std::string_view label, bool &checked, std::string_view help);

            /// <summary>
            /// A scrolling list. Pass the counted noun ("3 Files") for a disclosure, or leave it open.
            /// </summary>
            void files(std::string_view key, std::span<const std::string> names, std::string_view counted = {});

            /// <summary>
            /// A moving bar, or a measured fraction and its count when total is known.
            /// </summary>
            void progress(usize done = 0, usize total = 0);

            /// <summary>
            /// Closes the dialog (from inside its scope); the focus goes back to the window that had it.
            /// </summary>
            void close();
    };

    /*-----------------------------------------------------------------------*/
    // Tooltips

    /// <summary>
    /// A tooltip's size around a text of 'textSize' (pure): the text plus the padding on each side, at the tokens'
    /// scale.
    /// </summary>
    [[nodiscard]] CONJURE_API math::vec2 tooltip_size(const math::vec2 &textSize, const token_set &tokens) noexcept;

    /// <summary>
    /// Shows 'text' in a tooltip while the pointer rests on the widget submitted last (ImGui's last item), also when
    /// it is disabled: a CAPTION label on the POPUP surface inside a POPUP_LINE edge (show_tooltip). Nothing for an
    /// empty text, without a current kit context, or while the widget is not hovered. Returns whether the tooltip was
    /// shown this frame.
    /// </summary>
    CONJURE_API bool tooltip(std::string_view text);

    /// <summary>
    /// True when the widget submitted last shows its tooltip now by the kit's tooltip rule: the pointer has rested on
    /// it past ImGui's delay, or a navigation key moved the keyboard's focus to it and the focus rested
    /// KEYBOARD_TOOLTIP_DELAY; never while the widget is held down (ImGui's active item) or a mouse button is down,
    /// never while the pointer has not moved since a popup closed or a press, nor on an item a closing popup gave the
    /// focus back to. A widget that decides itself what its tooltip explains (a part of it under the
    /// pointer, a text it works out) asks this, then calls show_tooltip: kit::tooltip asks it too. False without a
    /// current kit context.
    /// </summary>
    [[nodiscard]] CONJURE_API bool tooltip_due();

    /// <summary>
    /// Shows 'text' in a tooltip at the pointer now, whatever is hovered (a widget that knows its own hover): a CAPTION
    /// label on the POPUP surface inside a POPUP_LINE edge. A text wider than TOOLTIP_MAX_WIDTH (at most the display
    /// less the padding), or of several lines, shows whole: its lines break at its line breaks and wrap at that width
    /// between words (a word wider than the width breaks between characters), one LABEL recording the whole text. In a
    /// drag and drop source or target (the chip a carried row, tile or colour shows) it is opaque as well, where ImGui
    /// alone draws a drag's tooltip at 60 % of its fill's opacity. Nothing for an empty text or without a current kit
    /// context.
    /// </summary>
    CONJURE_API void show_tooltip(std::string_view text);
}
