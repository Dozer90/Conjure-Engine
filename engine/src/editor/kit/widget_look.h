#pragma once

#include "conjure/editor/kit/layout.h"
#include "conjure/editor/kit/paint.h"
#include "conjure/editor/kit/record.h"
#include "conjure/editor/kit/tokens.h"
#include "conjure/editor/kit/widget.h"

#include "conjure/core/types.h"

#include <array>
#include <optional>
#include <string>
#include <string_view>

// The state rules the kit's controls and fields share (docs/design/04b_editor_widget_kit.md 3.16.2, derived states):
// which colour token a surface takes at rest, hovered and held, the focus ring, and how a widget's scope is opened at
// an explicit rectangle or at its measured size. Private to the editor's libraries: the kit's own files, and the
// editor's panels that draw a kit-looking control of their own (the Scene panel's axis balls, the Inspector's entity
// pin) so it keeps the kit's states and pointer. Never in a public header, so no game code reaches it. No ImGui.

namespace conjure::editor::kit {
    struct button_props;
    struct checkbox_props;
    struct dropdown_props;
    struct edit_result;
    struct search_field_props;
}

namespace conjure::editor::kit::detail {

    /// <summary>Also used by dock chrome, where the bar paints after its controls were submitted.</summary>
    void paint_field_dropdown(
      const painter &paint,
      const rect &bounds,
      const dropdown_props &props,
      item_state_flags look,
      bool disabled,
      widget_scope *scope
    );

    void paint_checkbox(
      const painter &paint,
      const rect &bounds,
      const checkbox_props &props,
      item_state_flags look,
      bool disabled,
      widget_scope *scope
    );

    /// <summary>
    /// A surface's fill at rest, under the pointer and while held.
    /// </summary>
    struct state_fills {
        colour_token rest = colour_token::CONTROL;
        colour_token hovered = colour_token::CONTROL_HOVERED;
        colour_token held = colour_token::CONTROL_HELD;

        /// <summary>
        /// The fill for a widget's look: held wins over hovered.
        /// </summary>
        [[nodiscard]] constexpr colour_token pick(item_state_flags look) const noexcept {
            if ((look & item_state_flags::HELD) == item_state_flags::HELD) {
                return held;
            }
            if ((look & item_state_flags::HOVERED) == item_state_flags::HOVERED) {
                return hovered;
            }
            return rest;
        }
    };

    /// <summary>
    /// A framed control's fills in a tone (the value button, the inspector's entity pin).
    /// </summary>
    [[nodiscard]] constexpr state_fills framed_fills(tone emphasis) noexcept {
        switch (emphasis) {
            case tone::ACCENT:
                return {colour_token::ACCENT_SOFT, colour_token::SELECTED_HOVERED, colour_token::SELECTED_HELD};
            case tone::PLAY:
                return {colour_token::PLAY_SOFT, colour_token::PLAY_HOVERED, colour_token::PLAY_HELD};
            case tone::PERSIST:
                return {colour_token::PERSIST_SOFT, colour_token::PERSIST_HOVERED, colour_token::PERSIST_HELD};
            case tone::PREFAB:
                return {colour_token::PREFAB_SOFT, colour_token::PREFAB_SOFT, colour_token::PREFAB_SOFT};
            case tone::ERR:
                // Filled at rest: an outline alone read as a disabled button (3.16.12).
                return {colour_token::ERROR_SOFT, colour_token::ERROR_HOVERED, colour_token::ERROR_HELD};
            case tone::WARNING:
                return {colour_token::CLEAR, colour_token::ALERT_HOVERED, colour_token::ALERT_HELD};
            case tone::NONE:
            default:
                return {colour_token::CONTROL, colour_token::CONTROL_HOVERED, colour_token::CONTROL_HELD};
        }
    }

    /// <summary>
    /// A borderless control's fills (a ghost button, an icon button or toggle that is off): clear at rest, towards its
    /// text under the pointer and away from it held, on every surface it sits on, or between the surface and the
    /// hovered fill where the surface lies at that pole (High contrast's black; the one state rule, 3.16.12).
    /// </summary>
    inline constexpr state_fills GHOST_FILLS = {
        colour_token::CLEAR, colour_token::GHOST_HOVERED, colour_token::GHOST_HELD,
    };

    /// <summary>
    /// A borderless button's fills in a tone: the warning and error tones' own steps, which keep their colours
    /// readable (clear at rest), else GHOST_FILLS.
    /// </summary>
    [[nodiscard]] constexpr state_fills ghost_fills(tone emphasis) noexcept {
        if (emphasis == tone::WARNING || emphasis == tone::ERR) {
            return {colour_token::CLEAR, colour_token::ALERT_HOVERED, colour_token::ALERT_HELD};
        }
        return GHOST_FILLS;
    }

    /// <summary>
    /// A sunken box pressed as a button (a clear checkbox's box, a FIELD dropdown): sunken at rest and under the
    /// pointer, which its edge shows as a field's does, and held SUNKEN_HELD, which lies MIN_HELD_STEP away from the
    /// text on sunken (as far as the pole allows), or the ghost's press between sunken and the ghost's hover where
    /// sunken lies at that pole (3.16.12).
    /// </summary>
    inline constexpr state_fills SUNKEN_FILLS = {
        colour_token::SUNKEN, colour_token::SUNKEN, colour_token::SUNKEN_HELD,
    };

    /// <summary>
    /// The accent fill's states (a primary button, a ticked checkbox). Text and icons on them take ACCENT_FILL_TEXT,
    /// the theme's accentText (white or black only where no fill of the accent's hue lets it read), which reads on
    /// each: ACCENT_FILL is accent with the lightness it needs, so the raw accent, which accentText need not read on,
    /// fills none of them.
    /// </summary>
    inline constexpr state_fills ACCENT_FILLS = {
        colour_token::ACCENT_FILL, colour_token::ACCENT_HOVERED, colour_token::ACCENT_HELD,
    };

    /// <summary>
    /// The fill of a disabled toggle or pin: the control fill when it is on, none when off. The tone's own fill under
    /// the dimmed content would be unreadable (High contrast's accent is a bright yellow), so a disabled control keeps
    /// its on state as a plain fill and its content in DISABLED_TEXT.
    /// </summary>
    [[nodiscard]] constexpr colour_token disabled_fill(bool on) noexcept {
        return on ? colour_token::CONTROL : colour_token::CLEAR;
    }

    /// <summary>
    /// The edge of a disabled toggle or pin: the disabled edge when it is on, none when off. Where the control fill is
    /// the colour of what lies under it (High contrast's control, sunken and panel are one black), the edge is what
    /// still shows that the control is on, as a disabled framed button keeps its edge.
    /// </summary>
    [[nodiscard]] constexpr colour_token disabled_line(bool on) noexcept {
        return on ? colour_token::DISABLED_LINE : colour_token::CLEAR;
    }

    /// <summary>
    /// The text colour of a tone's soft surface (NONE: text).
    /// </summary>
    [[nodiscard]] inline colour_token tone_text(tone emphasis) noexcept {
        return colours_of(emphasis).text;
    }

    /// <summary>
    /// The edge of an enabled field: an edit in progress (or a held look) is accent; then INVALID's error, PERSISTED's
    /// persist, a hover's faint, and controlLine at rest. A disabled field's edge is DISABLED_LINE, which its caller
    /// takes instead.
    /// </summary>
    [[nodiscard]] colour_token field_line(item_state_flags look, bool editing, bool invalid, bool persisted) noexcept;

    /// <summary>
    /// Joins a part's edit_result into a composite's (a vector field's components, a colour picker's surfaces and
    /// fields): started, changed, committed, cancelled, submitted, or refused when any part was.
    /// </summary>
    constexpr void join_results(edit_result &into, const edit_result &part) noexcept {
        into.started = into.started || part.started;
        into.changed = into.changed || part.changed;
        into.committed = into.committed || part.committed;
        into.cancelled = into.cancelled || part.cancelled;
        into.submitted = into.submitted || part.submitted;
        into.refused = into.refused || part.refused;
    }

    /// <summary>
    /// Paints the 1 px focus ring just outside 'bounds' when the look shows the navigation focus.
    /// </summary>
    void focus_ring(
      const painter &paint,
      item_state_flags look,
      const rect &bounds,
      f32 radius,
      corner_flags corners = corner_flags::ALL
    );

    /// <summary>
    /// The widget options of a kind: interactive and focusable unless 'passive'.
    /// </summary>
    [[nodiscard]] widget_options options_of(widget_kind kind, bool passive = false) noexcept;

    /// <summary>
    /// The options of a field: passive (the field runs its own activation: a click starts an edit, ButtonBehavior
    /// would end it on release), hovered, focusable by keyboard navigation, and open for typing when Tab reaches it.
    /// </summary>
    [[nodiscard]] widget_options field_options(widget_kind kind) noexcept;

    /// <summary>
    /// The ordinary search field with part of its frame reserved on the right for a panel action. The caret
    /// scrolls before that action, even when typing at the end of a long message.
    /// </summary>
    [[nodiscard]] edit_result search_with_tail(
      std::string_view key,
      std::string &value,
      const search_field_props &props,
      const std::optional<rect> &bounds,
      f32 tail
    );

    /// <summary>
    /// The options of a composite's frame (a segmented control's track, a vector field): passive, never hovered,
    /// never focused, so its parts take the hover and the focus.
    /// </summary>
    [[nodiscard]] widget_options frame_options(widget_kind kind) noexcept;

    /// <summary>
    /// The rectangle a widget of 'size' takes when no rectangle is given and it fills: the width left on the line
    /// when 'width' is 0 (outside a layout host), else 'width'.
    /// </summary>
    [[nodiscard]] math::vec2 fill_size(const math::vec2 &size, f32 width);

    /// <summary>
    /// Runs 'body' with a widget scope at 'bounds' when given, else at 'size' (the layout cursor or the host).
    /// </summary>
    template <typename BodyType>
    decltype(auto) with_scope(
      std::string_view key,
      const std::optional<rect> &bounds,
      const math::vec2 &size,
      const widget_options &options,
      BodyType &&body
    ) {
        if (bounds.has_value()) {
            widget_scope scope(key, *bounds, options);
            return body(scope);
        }
        widget_scope scope(key, size, options);
        return body(scope);
    }

    /// <summary>
    /// The most bytes of a field key: its hidden label "##<key>" lives in a fixed buffer, so drawing a field never
    /// allocates.
    /// </summary>
    inline constexpr usize MAX_FIELD_KEY = 125;

    /// <summary>
    /// A field's hidden label, "##<key>", zero-terminated (the label TempInputText rehashes, phase 0 memo).
    /// </summary>
    class hidden_label final {
        private:
            std::array<char, MAX_FIELD_KEY + 3> mText = {};
            usize mLength = 0;

        public:
            /// <summary>
            /// The label of 'key'. Asserts on a key longer than MAX_FIELD_KEY; in a build without asserts it is cut.
            /// </summary>
            explicit hidden_label(std::string_view key) noexcept;

        public:
            [[nodiscard]] const char *c_str() const noexcept {
                return mText.data();
            }

            [[nodiscard]] std::string_view view() const noexcept {
                return std::string_view(mText.data(), mLength);
            }
    };

    /// <summary>
    /// Writes 'index' as decimal text into 'buffer' (the key of a composite's part) and returns it.
    /// </summary>
    [[nodiscard]] std::string_view index_key(usize index, std::array<char, 24> &buffer) noexcept;

    /// <summary>
    /// One line of a wrapped text: its text ends at 'end' (the spaces after its last word left out), and the next line
    /// starts at 'next'.
    /// </summary>
    struct wrapped_line {
        usize end = 0;
        usize next = 0;
    };

    /// <summary>
    /// The line of 'text' that starts at 'start' when lines wrap at 'width' pixels of 'role': as many whole words as
    /// fit, a line break ending it earlier; a first word wider than the width alone breaks after the last character
    /// that fits (one at least). Spaces at a line's start after a line break are kept (an indented line of a stack
    /// trace); after a wrap they are skipped. Defined in popups.cpp (a tooltip's text, an empty state's line).
    /// </summary>
    [[nodiscard]] wrapped_line wrap_line(
      std::string_view text,
      usize start,
      f32 width,
      const text_metrics &metrics,
      type_role role
    );

    /// <summary>
    /// Calls 'each' with every line of 'text' wrapped at 'width' pixels of 'role' (wrap_line), a line ending in a
    /// carriage return without it. Allocates nothing.
    /// </summary>
    template <typename Each>
    void for_each_wrapped_line(
      std::string_view text,
      f32 width,
      const text_metrics &metrics,
      type_role role,
      Each &&each
    ) {
        usize start = 0;
        while (start < text.size()) {
            const wrapped_line line = wrap_line(text, start, width, metrics, role);
            std::string_view shown = text.substr(start, line.end - start);
            if (!shown.empty() && shown.back() == '\r') {
                shown.remove_suffix(1);
            }
            each(shown);
            if (line.next <= start) {
                break;
            }
            start = line.next;
        }
    }

    /// <summary>
    /// The longest hex a colour is spelt in: "#rrggbbaa".
    /// </summary>
    inline constexpr usize HEX_TEXT_SIZE = 9;

    /// <summary>
    /// A colour's hex as theme files spell it ("#rrggbb", "#rrggbbaa" while translucent: theme.h's to_string), written
    /// into 'buffer' without allocating (the colour picker's hex field, the colour swatch's Copy hex). Defined in
    /// colour_picker.cpp.
    /// </summary>
    [[nodiscard]] std::string_view hex_text(
      const theme_colour &colour,
      std::array<char, HEX_TEXT_SIZE> &buffer
    ) noexcept;

    /// <summary>
    /// True when the item submitted last shows its tooltip now: ImGui's tooltip rule for it (IsItemHovered with
    /// ImGuiHoveredFlags_ForTooltip and 'hoveredFlags', an ImGuiHoveredFlags: the delay and the stationary pointer, or
    /// the keyboard's focus while ImGui's cursor shows) and the kit's on top (kit_context::tooltip_allowed: the
    /// keyboard's focus only after a navigation key moved it there and a deliberate dwell, the pointer never left
    /// resting as a popup closed or a press ended, nor while a button is down), never for the item held down (ImGui's
    /// active item). Every tooltip the kit shows over an item goes through it, and kit::tooltip_due, the
    /// public form, with no flags. Defined in popups.cpp.
    /// </summary>
    [[nodiscard]] bool tooltip_due(i32 hoveredFlags);

    /// <summary>
    /// The key a revealed label (reveal_label) is recorded under.
    /// </summary>
    inline constexpr std::string_view LABEL_REVEAL_KEY = "#label_reveal";

    /// <summary>
    /// Shows a property's label whole while the pointer rests in 'target' and 'slot', its label slot, cuts it
    /// (cuts_text): in place, on the slot's line from the slot's left edge, in BODY, over what lies beside the slot, on
    /// the POPUP surface with a popup's edge and shadow. At once, without a tooltip's delay, in a window of its own
    /// that never takes the pointer: no panel's clip cuts it, and it stays on the display (moved left or up at its
    /// edges, cut where the display is narrower). 'target' is the slot, or more of the row where the slot is too narrow
    /// to rest on. In 'ink' where that reads on POPUP at MIN_TEXT_CONTRAST, else in
    /// BODY_TEXT. Asked right after the row's or the group's own item, which has to be under the pointer. Nothing while
    /// a mouse button is down, something is dragged, a popup is open over the row or the field being typed in would lie
    /// under it. Returns where it lies, recorded as
    /// an OVERLAY keyed LABEL_REVEAL_KEY; nullopt when it does not show. Defined in popups.cpp.
    /// </summary>
    std::optional<rect> reveal_label(
      std::string_view label,
      const rect &slot,
      const rect &target,
      colour_token ink
    );

    /// <summary>
    /// The tooltip a dragged tile or row shows at the pointer: 'label', its name, and under it why the target there
    /// does not take it (kit_context::drag_refusal), while one says so. It stays inside the window and off the arrow.
    /// </summary>
    void show_drag_label(std::string_view label);

    /// <summary>
    /// kit::show_tooltip, kept off 'clearOf' (a revealed label, a drag's arrow) when given: at the pointer, but under
    /// that rectangle, or above it where the display ends. Defined in popups.cpp.
    /// </summary>
    void show_tooltip_clear_of(std::string_view text, const std::optional<rect> &clearOf);

    /// <summary>
    /// Asks for the pointer a button-like widget shows under the pointer: the pointing hand while a click on it acts
    /// ('clickable'), the forbidden sign while it is disabled, nothing while it is neither (a read-only checkbox, a
    /// covered pin keep the arrow). It asks nothing where an item drawn earlier in the frame asked for another shape (a
    /// resize grip, a text field), where another window covers the widget, or while another item holds the mouse.
    /// Called right after the widget's scope opens, while it is ImGui's last item. Defined in widget.cpp.
    /// </summary>
    void pointer_cursor(const widget_scope &scope, bool clickable = true);

    /// <summary>
    /// What a row of a list has of the pointer and of the keyboard.
    /// </summary>
    struct row_reach {
        bool pointed = false;       // the pointer is on it (widget_scope::hovered() also says so of the keyboard's row)
        bool focused = false;       // the keyboard is on it and shows where it is, so Enter presses it
    };

    /// <summary>
    /// For a list that lights one row, the one Enter opens: keeps the pointer and the keyboard on the same row. The row
    /// the pointer is on takes the keyboard, which goes on from there; once the pointer has left it ('wasPointed': it
    /// was the pointed row in the last frame), nothing shows where the keyboard is. The 'first' row is where the
    /// keyboard starts in a window that appears, without showing it. An arrow key pressed while nothing shows where the
    /// keyboard is lights that row instead of going on from it. Called for every row right after its scope opens, while
    /// it is ImGui's last item. Defined in widget.cpp.
    /// </summary>
    [[nodiscard]] row_reach reach_row(const widget_scope &row, bool first, bool wasPointed);

    /// <summary>
    /// Shows nowhere where the keyboard is until a key moves it: for a menu the pointer opened over a row reach_row()
    /// gave the keyboard, which would light the menu's first item. Defined in widget.cpp.
    /// </summary>
    void hide_keyboard_focus();

    /// <summary>
    /// True while keyboard navigation has the focus on the item 'id' and shows it (the focus ring). A field that is
    /// typed in shows none: ask its edit (edit_session::owns). Defined in widget.cpp.
    /// </summary>
    [[nodiscard]] bool has_keyboard_focus(u32 id) noexcept;

    /// <summary>
    /// ImGui's DRAG_MOUSE_THRESHOLD_FACTOR: a drag starts at half the mouse drag threshold (imgui_widgets.cpp), as the
    /// kit's number fields' scrub and its dividers' drags do.
    /// </summary>
    inline constexpr f32 DRAG_THRESHOLD_FACTOR = 0.5f;

    /// <summary>
    /// True once the left button's press has become a drag: the pointer's position is valid and it has gone at least
    /// the drag threshold (ImGui's MouseDragThreshold times DRAG_THRESHOLD_FACTOR) across from where the button went
    /// down, at any time while it was down or in the frame it comes up (ImGui keeps the distance only while the button
    /// is down, so a quick drag that first moves in that frame counts too). Only horizontal travel counts: the
    /// dividers it serves move across, so a press that slips up or down is still a click. A 1 or 2 px wobble of a
    /// click is no drag. The column dividers of the property grid, the table and the log list start a drag on it.
    /// Defined in widget.cpp.
    /// </summary>
    [[nodiscard]] bool drag_past_threshold();

    /// <summary>
    /// A dragged width the kit's width store keeps (#352) as "<scope><separator><name>": the current window's state at
    /// 'width' (pixels at 100 %); without a store, a scope or a name, none is kept. seed_width puts the store's width
    /// in the state the first time the window needs it. track_width, after a grip's frame: the store hears of the
    /// width once at the release ending a drag that 'moved', never during it, and forgets it at a 'reset'. keep_width
    /// tells the store. Defined in widget.cpp.
    /// </summary>
    struct kept_width {
        u32 width = 0;
        std::string_view scope = {};
        std::string_view name = {};
        char separator = '/';
    };
    void seed_width(const kept_width &kept);
    void track_width(const kept_width &kept, bool reset, bool pressed, bool held, bool moved);
    void keep_width(const kept_width &kept, std::optional<f32> width);

    /// <summary>
    /// For a divider's strip submitted before the rows it lies over, which takes the left button only: unless it is
    /// held, gives ImGui's hovered id back after its own hover test, so the row under it is hovered there too and
    /// keeps its tooltip and its right-click menu. A left press still goes to the strip, the first item under the
    /// pointer, and once the strip holds the mouse no row is hovered. Called right after the strip's scope opens.
    /// Defined in widget.cpp.
    /// </summary>
    void share_hover(const widget_scope &scope);

    /// <summary>
    /// Paints a button a click never acts on (the Inspector's covered entity pin, #331) and records its name as
    /// kit::draw does: never pressed, so never stepped, its rest fill under the pointer and held alike, as a covered
    /// pin_toggle's. The focus ring still shows. Defined in controls.cpp.
    /// </summary>
    void draw_inert(widget_scope &scope, const button_props &props);
}
