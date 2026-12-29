#pragma once

#include "conjure/editor/kit/layout.h"
#include "conjure/editor/kit/paint.h"
#include "conjure/editor/kit/tokens.h"
#include "conjure/editor/kit/widget.h"

#include "conjure/core/api.h"
#include "conjure/core/math.h"
#include "conjure/core/types.h"

#include <optional>
#include <span>
#include <string_view>

// The kit's controls (docs/design/04b_editor_widget_kit.md 3.16.4): buttons, icon buttons, toggles, the segmented
// control, the checkbox, the pin toggle, badges, dots, labels, separators and the dropdown, at the mockup's sizes
// (3.16.3) and in its tokens.
//
// Each control follows the widget pattern of widget.h: a props struct (what to show, including its state, such as a
// toggle being on: the model owns the state, the control reports the press), a pure measure(props, text_metrics,
// token_set) that needs no ImGui, a draw(widget_scope &, props) and a free function. The free functions take an
// optional rectangle: without one the control goes at the layout cursor (or where the current layout_host puts it)
// at its measured size, with one (a row_layout slot) exactly there.
//
//   if (kit::button("layout", {.label = "Layout", .detail = "Default", .dropdown = true})) { open_layout_menu(); }
//   if (kit::toggle("move", {.icon = "tool.move", .label = "Move (W)", .on = tool == tool_kind::MOVE})) { ... }
//
// The states the mockup does not draw are derived (3.16.2, 3.16.12) and approved in the Widget gallery: hovered and
// held fills from the derived colour tokens (hovered towards the side the content lies on, held away from it, so
// under a light text a control lightens under the pointer and darkens pressed; a fill already black, as High
// contrast's, presses between rest and hover), an open dropdown's own look, a 1 px focus ring in FOCUS_RING just
// outside a control that keyboard navigation focused, and the disabled look (inside a disabled_scope, one for every
// tone and look): content in DISABLED_TEXT, the control fill with a DISABLED_LINE edge (neither for a ghost), and a
// toggle or pin that is on keeping a plain control fill with a DISABLED_LINE edge; no hover. Interactive controls
// need a key unique in their window; passive ones (badge, dot, label, separator) take none. Main thread, inside an
// ImGui frame and window, with a current kit context.

namespace conjure::editor::kit {

    /*-----------------------------------------------------------------------*/
    // Shared choices

    /// <summary>
    /// The height of a value button or a dropdown: REGULAR 26 (the toolbar's), SMALL 24 (the view-options strip, the
    /// prefab buttons), TINY 22 (menu items, tool rows), LARGE 28 (Add component).
    /// </summary>
    enum class control_height : u8 {
        REGULAR = 0,
        SMALL,
        TINY,
        LARGE
    };

    /// <summary>
    /// A control height in pixels at the tokens' scale.
    /// </summary>
    [[nodiscard]] CONJURE_API f32 height_of(control_height height, const token_set &tokens) noexcept;

    /// <summary>
    /// The size of an icon button or toggle: REGULAR 28 x 26 (tools, history), PLAY 34 x 26 (the play group), HEADER
    /// 22 x 22 (a header's action), SMALL 24 x 24 (the Scene view's options strip).
    /// </summary>
    enum class icon_button_size : u8 {
        REGULAR = 0,
        PLAY,
        HEADER,
        SMALL
    };

    /// <summary>
    /// An icon button size in pixels at the tokens' scale.
    /// </summary>
    [[nodiscard]] CONJURE_API math::vec2 size_of(icon_button_size size, const token_set &tokens) noexcept;

    /*-----------------------------------------------------------------------*/
    // Buttons

    /// <summary>
    /// How a button is drawn: FRAMED is the value button (.tb: control fill, controlLine edge), GHOST the menu bar's
    /// borderless one, DASHED Add component's unfilled dashed controlLine outline (a ghost inside it: clear at rest,
    /// the ghost's steps under the pointer and pressed), PRIMARY the accent-filled call to action: ACCENT_FILL,
    /// accent with the lightness its ink reads on, and its content in that ink, ACCENT_FILL_TEXT (the theme's
    /// accentText; white or black only where no fill of the accent's hue lets it read, 3.16.12).
    /// </summary>
    enum class button_look : u8 {
        FRAMED = 0,
        GHOST,
        DASHED,
        PRIMARY
    };

    /// <summary>
    /// A button: an optional leading icon, the label (CONTROL), a muted detail ("Local", "Default"; MONO when it is a
    /// number, as Snap's "0.5"), a shortcut hint ("F") and a trailing chevron, in that order with GAP_ROW between
    /// them. The hint is faint at rest; hovered or held, and on a tone, it takes the detail's colour, which those fills
    /// keep readable (3.16.12). A tone recolours a FRAMED or GHOST button (PERSIST: the inspector's entity pin while it
    /// keeps the entity). A button without a label (an icon-only one, such as the toolbar's Snap) records 'name' as its
    /// accessible name: never drawn, it is the widget's text in the frame record, as an icon button's label is.
    /// </summary>
    struct button_props {
        std::string_view label = {};
        std::string_view icon = {};             // an icon name of the kit's registry ("snap.grid"); empty: none
        std::string_view name = {};             // the accessible name, recorded as the widget's text when the label is
                                                // empty (an icon-only button)
        std::string_view detail = {};
        std::string_view shortcut = {};
        button_look look = button_look::FRAMED;
        tone emphasis = tone::NONE;
        control_height height = control_height::REGULAR;
        metric iconSize = metric::ICON;         // 14 (Snap); PIN_ICON 13 (the entity pin), ICON_SMALL 12 (Add)
        bool monoDetail = false;                // the detail in MONO
        bool dropdown = false;                  // the trailing chevron.down
        bool compact = false;                   // padding PAD_SEARCH (8) instead of PAD_CONTROL (10): the Entity button
        bool fill = false;                      // at the cursor, take the width left on the line; content centred
        corner_flags corners = corner_flags::ALL;   // the rounded corners: LEFT for a button joined to the field
                                                    // after it (the toolbar's Snap and its step); DASHED rounds all
        bool open = false;                      // the opener of a popup that is up (the toolbar's Layout and its
                                                // menu): an open dropdown's look (3.16.12, S2)
    };

    /// <summary>
    /// The button's natural size: padding, its parts and their gaps, and its height. Pure.
    /// </summary>
    [[nodiscard]] CONJURE_API math::vec2 measure(
      const button_props &props,
      const text_metrics &metrics,
      const token_set &tokens
    );

    /// <summary>
    /// Paints a button in its scope, records its name as its accessible name when it has no label, and returns whether
    /// it was pressed.
    /// </summary>
    CONJURE_API bool draw(widget_scope &scope, const button_props &props);

    /// <summary>
    /// A button (widget_kind::BUTTON); true in the frame it is pressed (by the mouse, or by keyboard or gamepad
    /// activation while it has the navigation focus).
    /// </summary>
    [[nodiscard]] CONJURE_API bool button(
      std::string_view key,
      const button_props &props,
      const std::optional<rect> &bounds = std::nullopt
    );

    /*-----------------------------------------------------------------------*/
    // Icon buttons and toggles

    /// <summary>
    /// A borderless icon button (.ib): transparent at rest, the icon centred. 'label' is its accessible name ("Undo
    /// (Ctrl+Z)"): never drawn, it is recorded as the widget's text in the frame record, where tests find it (no
    /// protocol command reads the frame record yet).
    /// </summary>
    struct icon_button_props {
        std::string_view icon = {};
        std::string_view label = {};
        icon_button_size size = icon_button_size::REGULAR;
        metric iconSize = metric::ICON_LARGE;   // 16 (tools, history); ICON 14 (play), ICON_SMALL 12 (header action)
        colour_token iconColour = colour_token::BODY_TEXT;     // PLAY for the Play button
    };

    /// <summary>
    /// The icon button's size: its icon_button_size (the text metrics are not read). Pure.
    /// </summary>
    [[nodiscard]] CONJURE_API math::vec2 measure(
      const icon_button_props &props,
      const text_metrics &metrics,
      const token_set &tokens
    );

    /// <summary>
    /// Paints an icon button in its scope, records its label as its accessible name, and returns whether it was
    /// pressed.
    /// </summary>
    CONJURE_API bool draw(widget_scope &scope, const icon_button_props &props);

    /// <summary>
    /// An icon button (widget_kind::ICON_BUTTON); true in the frame it is pressed.
    /// </summary>
    [[nodiscard]] CONJURE_API bool icon_button(
      std::string_view key,
      const icon_button_props &props,
      const std::optional<rect> &bounds = std::nullopt
    );

    /// <summary>
    /// An icon button with an on state (.ib-on): on, it takes the tone's soft fill and its text colour (ACCENT:
    /// accentSoft and accentText; PLAY: playSoft and playText, the toolbar's Play toggle while paused; PERSIST:
    /// persistSoft and persist). A label is drawn after the icon only when 'showLabel' is set; otherwise it is the
    /// accessible name.
    /// </summary>
    struct toggle_props {
        std::string_view icon = {};
        std::string_view label = {};
        icon_button_size size = icon_button_size::REGULAR;
        metric iconSize = metric::ICON_LARGE;
        colour_token iconColour = colour_token::BODY_TEXT;     // the icon's colour while off
        tone emphasis = tone::ACCENT;
        bool on = false;
        bool showLabel = false;                 // draw the label (CONTROL) after the icon; the width then fits it
    };

    /// <summary>
    /// A toggle's size: its icon_button_size or, with 'showLabel' and a label, the label (CONTROL) with PAD_CONTROL on
    /// each side, plus the icon and GAP_ROW when it has one, by that size's height. Pure.
    /// </summary>
    [[nodiscard]] CONJURE_API math::vec2 measure(
      const toggle_props &props,
      const text_metrics &metrics,
      const token_set &tokens
    );

    /// <summary>
    /// Paints a toggle in its scope (its label as the accessible name unless it is drawn) and returns whether it was
    /// pressed.
    /// </summary>
    CONJURE_API bool draw(widget_scope &scope, const toggle_props &props);

    /// <summary>
    /// A toggle (widget_kind::TOGGLE); true in the frame it is pressed (the caller turns its state over).
    /// </summary>
    [[nodiscard]] CONJURE_API bool toggle(
      std::string_view key,
      const toggle_props &props,
      const std::optional<rect> &bounds = std::nullopt
    );

    /*-----------------------------------------------------------------------*/
    // Segmented control

    /// <summary>
    /// One choice of a segmented control: an icon, a label, or both (the label is drawn when there is no icon, and is
    /// the accessible name otherwise).
    /// </summary>
    struct segment_item {
        std::string_view icon = {};
        std::string_view label = {};
    };

    /// <summary>
    /// A row of exclusive choices on a sunken track (radius RADIUS_GROUP, padding PAD_SEGMENT, gap GAP_SEGMENT, 30
    /// tall): each item a toggle, the selected one on. Icon items are icon_button_size wide; labelled items fit their
    /// label.
    /// </summary>
    struct segmented_props {
        std::span<const segment_item> items = {};
        usize selected = 0;                     // an index past the end selects none
        icon_button_size size = icon_button_size::REGULAR;
        metric iconSize = metric::ICON_LARGE;
        tone emphasis = tone::ACCENT;
    };

    /// <summary>
    /// The segmented control's size: the track's padding on each side, its items' widths and GAP_SEGMENT between
    /// them, by an item's height plus the padding above and below. Items past MAX_ROW_SLOTS are left out. Pure.
    /// </summary>
    [[nodiscard]] CONJURE_API math::vec2 measure(
      const segmented_props &props,
      const text_metrics &metrics,
      const token_set &tokens
    );

    /// <summary>
    /// The track's rectangle of each item of a segmented control placed at 'bounds' (pure; the free function's
    /// layout). Items past MAX_ROW_SLOTS are left out.
    /// </summary>
    [[nodiscard]] CONJURE_API row_arrangement arrange(
      const segmented_props &props,
      const rect &bounds,
      const text_metrics &metrics,
      const token_set &tokens
    );

    /// <summary>
    /// A segmented control (widget_kind::SEGMENTED; its items are TOGGLE widgets keyed by their index under the
    /// control's key); the index of the item pressed this frame, if any.
    /// </summary>
    [[nodiscard]] CONJURE_API std::optional<usize> segmented(
      std::string_view key,
      const segmented_props &props,
      const std::optional<rect> &bounds = std::nullopt
    );

    /*-----------------------------------------------------------------------*/
    // Checkbox and pin toggle

    /// <summary>
    /// A checkbox (.chk): a 14 px box (radius RADIUS_CHECKBOX, controlLine edge, sunken fill), ticked when checked:
    /// the accent fill (ACCENT_FILL) as fill and edge with a check.tick in its ink, ACCENT_FILL_TEXT (3.16.12: the
    /// tick, so High contrast does not rest on the fill alone). An optional label follows at GAP_CHECK (BODY, text) and
    /// the whole row (22 tall) takes the click. It takes a field's marks (a bool row of the inspector): PERSISTED a
    /// persist edge and a persistSoft ring outside, INVALID an error edge, READ_ONLY no fill and a muted tick (it never
    /// presses), MIXED a faint dash in a clear box instead of the tick (pressing it reports the press: the caller sets
    /// every value). 'partly' is for a box that stands for a group of which some is chosen: filled as a ticked one,
    /// with a dash in the tick's ink.
    /// </summary>
    struct checkbox_props {
        std::string_view label = {};
        bool checked = false;
        std::string_view name = {};             // the accessible name of a checkbox without a label, recorded and never
                                                // drawn (a section header's "Enabled")
        field_mark_flags marks = field_mark_flags::NONE;
        colour_token labelColour = colour_token::BODY_TEXT;
        bool menuRow = false;                   // inset the box and extend the hit area across a popup row
        bool partly = false;                    // some of the group it stands for is chosen, over 'checked'
    };

    /// <summary>
    /// The checkbox's size: the CHECKBOX square or, with a label, the box, GAP_CHECK and the label, by the taller of
    /// ROW and the label. Pure.
    /// </summary>
    [[nodiscard]] CONJURE_API math::vec2 measure(
      const checkbox_props &props,
      const text_metrics &metrics,
      const token_set &tokens
    );

    /// <summary>
    /// Paints a checkbox in its scope, records its label (or, without one, its name), and returns whether it was
    /// pressed (never while READ_ONLY).
    /// </summary>
    CONJURE_API bool draw(widget_scope &scope, const checkbox_props &props);

    /// <summary>
    /// A checkbox (widget_kind::CHECKBOX); true in the frame it is pressed (the caller turns 'checked' over).
    /// </summary>
    [[nodiscard]] CONJURE_API bool checkbox(
      std::string_view key,
      const checkbox_props &props,
      const std::optional<rect> &bounds = std::nullopt
    );

    /// <summary>
    /// The pin toggle (.pin): 20 x 20, radius RADIUS_FIELD, a 13 px persist.pin.outline in faint when off, a filled
    /// persist.pin in persist on persistSoft when on. 'icon' replaces both (the Persist table's action.remove).
    /// Two more looks show what wider or narrower pins keep (the inspector's, 3.16.12): 'partial' (pins inside keep
    /// part of the target) is the outline pin in persist with no fill, pressed and stepped as when off; 'covered' (a
    /// wider pin keeps the target) is the outline pin in persist on persistSoft, never stepped and never pressed, as
    /// only the wider pin's toggle changes it. covered wins over on, and on over partial. 'highlighted' is a pin drawn
    /// over a highlight band (a revealed row's persistSoft, 3.16.12): its faint outline, a hint that does not read on
    /// the band (2.4:1 in Synthwave), takes muted, as under the pointer.
    /// </summary>
    struct pin_toggle_props {
        std::string_view label = {};            // the accessible name, recorded and never drawn
        std::string_view icon = {};
        bool on = false;
        bool partial = false;
        bool covered = false;
        bool highlighted = false;
    };

    /// <summary>
    /// The pin toggle's size: the PIN square (the text metrics are not read). Pure.
    /// </summary>
    [[nodiscard]] CONJURE_API math::vec2 measure(
      const pin_toggle_props &props,
      const text_metrics &metrics,
      const token_set &tokens
    );

    /// <summary>
    /// Paints a pin toggle in its scope, records its label as its accessible name, and returns whether it was
    /// pressed (never while covered).
    /// </summary>
    CONJURE_API bool draw(widget_scope &scope, const pin_toggle_props &props);

    /// <summary>
    /// A pin toggle (widget_kind::PIN_TOGGLE); true in the frame it is pressed.
    /// </summary>
    [[nodiscard]] CONJURE_API bool pin_toggle(
      std::string_view key,
      const pin_toggle_props &props,
      const std::optional<rect> &bounds = std::nullopt
    );

    /*-----------------------------------------------------------------------*/
    // Passive controls

    /// <summary>
    /// A badge (a tab's count): BADGE text with PAD_FIELD on each side, 15 tall, radius RADIUS_BADGE, in the tone's
    /// soft fill and text colour (NONE: control and muted).
    /// </summary>
    struct badge_props {
        std::string_view text = {};
        tone emphasis = tone::PERSIST;
    };

    /// <summary>
    /// The badge's size: its text in BADGE with PAD_FIELD on each side, by BADGE_HEIGHT. Pure.
    /// </summary>
    [[nodiscard]] CONJURE_API math::vec2 measure(
      const badge_props &props,
      const text_metrics &metrics,
      const token_set &tokens
    );

    /// <summary>
    /// Paints a badge in its scope.
    /// </summary>
    CONJURE_API void draw(widget_scope &scope, const badge_props &props);

    /// <summary>
    /// A badge (widget_kind::BADGE, passive).
    /// </summary>
    CONJURE_API void badge(const badge_props &props, const std::optional<rect> &bounds = std::nullopt);

    /// <summary>
    /// A dot: the 6 px change dot (DOT, play) or the 7 px connected dot (STATUS_DOT, online).
    /// </summary>
    struct dot_props {
        colour_token colour = colour_token::PLAY;
        metric diameter = metric::DOT;
    };

    /// <summary>
    /// The dot's size: the square of its diameter (the text metrics are not read). Pure.
    /// </summary>
    [[nodiscard]] CONJURE_API math::vec2 measure(
      const dot_props &props,
      const text_metrics &metrics,
      const token_set &tokens
    );

    /// <summary>
    /// Paints a dot centred in its scope.
    /// </summary>
    CONJURE_API void draw(widget_scope &scope, const dot_props &props);

    /// <summary>
    /// A dot (widget_kind::DOT, passive), centred in its rectangle.
    /// </summary>
    CONJURE_API void dot(const dot_props &props, const std::optional<rect> &bounds = std::nullopt);

    /// <summary>
    /// A text in a type role and a colour token (widget_kind::LABEL, passive): the kit's replacement for ImGui's text
    /// widgets. In a rectangle narrower than the text it ends in an ellipsis; the whole text is recorded and logged.
    /// </summary>
    struct label_props {
        std::string_view text = {};
        type_role role = type_role::BODY;
        colour_token colour = colour_token::BODY_TEXT;
        text_align align = text_align::LEFT;
    };

    /// <summary>
    /// The label's size: its text measured in its role. Pure.
    /// </summary>
    [[nodiscard]] CONJURE_API math::vec2 measure(
      const label_props &props,
      const text_metrics &metrics,
      const token_set &tokens
    );

    /// <summary>
    /// Paints a label in its scope (in DISABLED_TEXT inside a disabled_scope), with an ellipsis when it does not fit.
    /// </summary>
    CONJURE_API void draw(widget_scope &scope, const label_props &props);

    /// <summary>
    /// A label (widget_kind::LABEL, passive). Inside a disabled_scope it is drawn in DISABLED_TEXT.
    /// </summary>
    CONJURE_API void label(const label_props &props, const std::optional<rect> &bounds = std::nullopt);

    /// <summary>
    /// Which way a separator runs.
    /// </summary>
    enum class separator_direction : u8 {
        VERTICAL = 0,           // .sep: 1 x 20 in controlLine, between toolbar items
        HORIZONTAL              // a structural 1 px line in line2 across the width left on the line
    };

    /// <summary>
    /// A separator: which way it runs.
    /// </summary>
    struct separator_props {
        separator_direction direction = separator_direction::VERTICAL;
    };

    /// <summary>
    /// The separator's size: LINE_WIDTH by SEPARATOR_HEIGHT when vertical; 0 by LINE_WIDTH when horizontal, which
    /// takes the width it is given. Pure.
    /// </summary>
    [[nodiscard]] CONJURE_API math::vec2 measure(
      const separator_props &props,
      const text_metrics &metrics,
      const token_set &tokens
    );

    /// <summary>
    /// Paints a separator across its scope.
    /// </summary>
    CONJURE_API void draw(widget_scope &scope, const separator_props &props);

    /// <summary>
    /// A separator (widget_kind::SEPARATOR, passive). A horizontal one at the cursor spans the width left on the line.
    /// </summary>
    CONJURE_API void separator(const separator_props &props = {}, const std::optional<rect> &bounds = std::nullopt);

    /*-----------------------------------------------------------------------*/
    // Dropdown

    /// <summary>
    /// How a dropdown is drawn: BUTTON is a FRAMED button with a chevron ("Layout Default", "All levels"); FIELD is
    /// a value field with a chevron at its end (an enum property, 3.16.12).
    /// </summary>
    enum class dropdown_look : u8 {
        BUTTON = 0,
        FIELD
    };

    /// <summary>
    /// A dropdown: the label (BUTTON: CONTROL text; FIELD: unused), the current value (BUTTON: the muted detail;
    /// FIELD: BODY in strong) and a chevron.down. While 'open' it has a look of its own (3.16.12): the hovered fill
    /// (BUTTON: CONTROL_HOVERED; FIELD: GHOST_HOVERED, the hover a borderless control takes, where the closed field
    /// keeps sunken) inside an edge in FOCUS_RING, the accent, its chevron turned to point up, so it differs from a
    /// closed one at rest, under the pointer and with the keyboard's focus ring. Pressed, open or not, it takes the
    /// held fill (BUTTON: CONTROL_HELD; FIELD: SUNKEN_HELD, as a clear checkbox's box). The menu it opens is the
    /// caller's.
    /// </summary>
    struct dropdown_props {
        std::string_view label = {};
        std::string_view value = {};
        dropdown_look look = dropdown_look::BUTTON;
        control_height height = control_height::REGULAR;   // a FIELD in a property row is TINY (22)
        bool open = false;
        bool fill = false;                      // at the cursor, take the width left on the line (FIELD: always)
        field_mark_flags marks = field_mark_flags::NONE;   // FIELD only, as a field's (fields.h): the persisted edge
                                                           // and ring, the error edge, READ_ONLY's clear fill and muted
                                                           // value, MIXED's dash for the value
        bool placeholder = false;               // FIELD: the value is a hint (an enum field's placeholder), in
                                                // faint, muted on a stepped fill (open, pressed)
        std::string_view icon = {};             // FIELD: optional leading icon, inside the same hit area
        bool destructive = false;               // FIELD: the selected action removes data
    };

    /// <summary>
    /// Visible text of a FIELD dropdown, excluding its icon, empty space, and chevron.
    /// </summary>
    [[nodiscard]] CONJURE_API rect dropdown_text(const dropdown_props &props, const rect &area);

    /// <summary>
    /// The dropdown's size: a BUTTON look's as the button of its label, value and chevron; a FIELD look's
    /// PAD_FIELD on each side of the value (BODY), GAP_ROW and the chevron, by its height. Pure.
    /// </summary>
    [[nodiscard]] CONJURE_API math::vec2 measure(
      const dropdown_props &props,
      const text_metrics &metrics,
      const token_set &tokens
    );

    /// <summary>
    /// Paints a dropdown in its scope (in the open look while 'open') and returns whether it was pressed.
    /// </summary>
    CONJURE_API bool draw(widget_scope &scope, const dropdown_props &props);

    /// <summary>
    /// A dropdown (widget_kind::DROPDOWN); true in the frame it is pressed (the caller opens or closes its menu).
    /// </summary>
    [[nodiscard]] CONJURE_API bool dropdown(
      std::string_view key,
      const dropdown_props &props,
      const std::optional<rect> &bounds = std::nullopt
    );

    /*-----------------------------------------------------------------------*/
    // Navigation rows and choice cards

    /// <summary>
    /// One page in the list at a settings window's left: CONTROL_HEIGHT tall, PAD_CONTROL inside, RADIUS_FIELD, the
    /// label in BODY. The page shown is 'selected': accentSoft with its label in accentText. Any other is clear at
    /// rest and takes a ghost button's fills under the pointer.
    /// </summary>
    struct nav_row_props {
        std::string_view label = {};
        bool selected = false;
    };

    /// <summary>
    /// A navigation row's size: its label and the padding; at the cursor it takes the width left on the line. Pure.
    /// </summary>
    [[nodiscard]] CONJURE_API math::vec2 measure(
      const nav_row_props &props,
      const text_metrics &metrics,
      const token_set &tokens
    );

    /// <summary>
    /// Paints a navigation row in its scope and returns whether it was pressed.
    /// </summary>
    CONJURE_API bool draw(widget_scope &scope, const nav_row_props &props);

    /// <summary>
    /// A navigation row (widget_kind::NAV_ROW); true in the frame it is pressed (the caller shows its page).
    /// </summary>
    [[nodiscard]] CONJURE_API bool nav_row(
      std::string_view key,
      const nav_row_props &props,
      const std::optional<rect> &bounds = std::nullopt
    );

    /// <summary>
    /// The picture area of a choice card and the card's width, in pixels at 100 %.
    /// </summary>
    inline constexpr f32 CHOICE_CARD_WIDTH = 138.0f;
    inline constexpr math::vec2 CHOICE_CARD_PICTURE = math::vec2(136.0f, 86.0f);

    /// <summary>
    /// A choice shown as a card: its name in CONTROL, centred over a sunken picture area, on a control fill with
    /// RADIUS_GROUP corners. The one chosen has an accent edge two lines wide and a strong name; any other a
    /// controlLine edge.
    /// </summary>
    struct choice_card_props {
        std::string_view label = {};
        bool selected = false;
    };

    /// <summary>
    /// A choice card's size: CHOICE_CARD_WIDTH by its name, its picture area (CHOICE_CARD_PICTURE's shape in the width
    /// inside its padding) and the padding. Pure.
    /// </summary>
    [[nodiscard]] CONJURE_API math::vec2 measure(
      const choice_card_props &props,
      const text_metrics &metrics,
      const token_set &tokens
    );

    /// <summary>
    /// Where a card at 'card' shows its picture. Pure.
    /// </summary>
    [[nodiscard]] CONJURE_API rect choice_card_picture(const rect &card, const token_set &tokens) noexcept;

    /// <summary>
    /// Paints a choice card in its scope, its picture area empty, and returns whether it was pressed.
    /// </summary>
    CONJURE_API bool draw(widget_scope &scope, const choice_card_props &props);

    /// <summary>
    /// A choice card (widget_kind::CHOICE_CARD); true in the frame it is pressed (the caller takes the choice). Paint
    /// the picture after it, in choice_card_picture().
    /// </summary>
    [[nodiscard]] CONJURE_API bool choice_card(
      std::string_view key,
      const choice_card_props &props,
      const std::optional<rect> &bounds = std::nullopt
    );

    /*-----------------------------------------------------------------------*/
    // Progress

    /// <summary>
    /// How long an indeterminate progress bar's segment takes to sweep its track one way, in seconds of ImGui's clock
    /// (it comes back over the next sweep).
    /// </summary>
    inline constexpr f32 PROGRESS_SWEEP_SECONDS = 1.2f;

    /// <summary>
    /// The share of an indeterminate progress bar's track its moving segment covers.
    /// </summary>
    inline constexpr f32 PROGRESS_SEGMENT_SHARE = 0.3f;

    /// <summary>
    /// A progress bar (3.16.4, the Export dialog's): a sunken track with a controlLine edge, ROW tall and radius
    /// RADIUS_FIELD, filled in the accent from its left by the fraction done, and an optional label after it, GAP_ROW
    /// apart (BODY muted: "42 %", "3 of 8 files"). Without a fraction the progress is indeterminate: an accent segment
    /// PROGRESS_SEGMENT_SHARE of the track long sweeps it to and fro. Passive: it takes no pointer and no keyboard.
    /// Disabled, the track is the control fill inside DISABLED_LINE, and the part done and the label DISABLED_TEXT.
    /// </summary>
    struct progress_props {
        std::optional<f32> fraction = std::nullopt;     // done, 0 to 1 (held there; one that is no number counts as 0);
                                                        // nullopt: indeterminate
        std::string_view label = {};                    // empty: none, the track takes the whole width
        f32 width = 0.0f;                               // at the cursor: 0 takes the width left on the line
    };

    /// <summary>
    /// Where a progress bar's parts land: the track (the bounds less the label and its gap), the part done (from the
    /// track's left by the fraction, in whole pixels; indeterminate, the segment where the clock puts it, a triangle
    /// wave of period twice PROGRESS_SWEEP_SECONDS) and the label (its measured width at the end; empty without one).
    /// </summary>
    struct progress_parts {
        rect track = {};
        rect done = {};
        rect label = {};

        [[nodiscard]] bool operator==(const progress_parts &) const = default;
    };

    /// <summary>
    /// A progress bar's size: 'width' (0 when it fills) by ROW. Pure.
    /// </summary>
    [[nodiscard]] CONJURE_API math::vec2 measure(
      const progress_props &props,
      const text_metrics &metrics,
      const token_set &tokens
    );

    /// <summary>
    /// Places a progress bar's parts in 'bounds' at 'seconds' of ImGui's clock (progress_parts). Pure.
    /// </summary>
    [[nodiscard]] CONJURE_API progress_parts arrange_progress(
      const progress_props &props,
      const rect &bounds,
      f64 seconds,
      const text_metrics &metrics,
      const token_set &tokens
    );

    /// <summary>
    /// A progress bar (widget_kind::PROGRESS, passive, recorded with its label) in 'bounds', or at the layout cursor
    /// across the width left on the line (or where the layout host puts it).
    /// </summary>
    CONJURE_API void progress(const progress_props &props, const std::optional<rect> &bounds = std::nullopt);

    /*-----------------------------------------------------------------------*/
    // Sparkline

    /// <summary>
    /// A sparkline's height when its props give none, in pixels at 100 % (the Profiler's frame-time history).
    /// </summary>
    inline constexpr f32 SPARKLINE_HEIGHT = 80.0f;

    /// <summary>
    /// The most points a sparkline draws: past it (or past one point per pixel column), each column draws the largest
    /// value of the samples it covers, so a spike is never lost.
    /// </summary>
    inline constexpr usize MAX_SPARKLINE_POINTS = 1024;

    /// <summary>
    /// A sparkline (3.16.4, replacing ImGui's PlotLines): a line through 'values' (oldest first, left to right) in
    /// 'colour' on a sunken box with a controlLine edge and radius RADIUS_FIELD, the values between 'minimum' (the
    /// bottom) and 'maximum' (the top) inside PAD_FIELD; a value past the range is held to its edge. 'label' (CAPTION
    /// muted) names the line at the box's top left. While the pointer rests on it, the sample under the pointer is
    /// marked with a dot and its value shows in a tooltip ("16.67 ms"). Disabled, the line and the label take
    /// DISABLED_TEXT and the edge DISABLED_LINE.
    /// </summary>
    struct sparkline_props {
        std::span<const f32> values = {};               // a value that is not finite is drawn at the bottom
        f32 minimum = 0.0f;
        f32 maximum = 0.0f;                             // at or below 'minimum' (or either not finite): the values'
                                                        // own smallest and largest
        std::string_view label = {};
        std::string_view unit = {};                     // after the value in the tooltip ("ms"); empty: none
        i32 decimals = 2;                               // the tooltip's digits after the point (0 to 6)
        colour_token colour = colour_token::ACCENT;
        f32 width = 0.0f;                               // at the cursor: 0 takes the width left on the line
        f32 height = 0.0f;                              // 0: SPARKLINE_HEIGHT at the tokens' scale
    };

    /// <summary>
    /// A sparkline's size: 'width' (0 when it fills) by its height. Pure.
    /// </summary>
    [[nodiscard]] CONJURE_API math::vec2 measure(
      const sparkline_props &props,
      const text_metrics &metrics,
      const token_set &tokens
    );

    /// <summary>
    /// The range a sparkline draws its values in, (bottom, top): props.minimum and props.maximum, or, where those give
    /// none, the smallest and largest finite value; a range without height (one value, a flat line, no finite value)
    /// spans one unit centred on it. Pure.
    /// </summary>
    [[nodiscard]] CONJURE_API math::vec2 sparkline_range(const sparkline_props &props) noexcept;

    /// <summary>
    /// The points of a sparkline in 'area' (its box less PAD_FIELD) written into 'points': one per value, or, when the
    /// values outnumber the area's whole pixel columns or the room in 'points', one per column taking the largest value
    /// of the samples it covers; left to right, the first at the area's left and the last at its right (a single point
    /// in the middle). Returns how many were written. Pure.
    /// </summary>
    [[nodiscard]] CONJURE_API usize sparkline_points(
      const sparkline_props &props,
      const rect &area,
      std::span<math::vec2> points
    ) noexcept;

    /// <summary>
    /// The index of the value a sparkline drawn in 'area' shows nearest 'x', as sparkline_points() places its points
    /// (for a column, the largest of the column's samples); nullopt without values or for an x outside the area. Pure.
    /// </summary>
    [[nodiscard]] CONJURE_API std::optional<usize> sparkline_sample_at(
      const sparkline_props &props,
      const rect &area,
      f32 x
    ) noexcept;

    /// <summary>
    /// A sparkline (widget_kind::SPARKLINE, passive and hoverable, recorded with its label) in 'bounds', or at the
    /// layout cursor across the width left on the line. 'key' identifies it for its hover and tooltip.
    /// </summary>
    CONJURE_API void sparkline(
      std::string_view key,
      const sparkline_props &props,
      const std::optional<rect> &bounds = std::nullopt
    );
}
