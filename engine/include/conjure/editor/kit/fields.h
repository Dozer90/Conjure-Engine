#pragma once

#include "conjure/editor/kit/layout.h"
#include "conjure/editor/kit/paint.h"
#include "conjure/editor/kit/tokens.h"
#include "conjure/editor/kit/widget.h"
#include "conjure/editor/theme.h"

#include "conjure/core/api.h"
#include "conjure/core/enum_flags.h"
#include "conjure/core/math.h"
#include "conjure/core/types.h"

#include <functional>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>

// The kit's fields (docs/design/04b_editor_widget_kit.md 3.16.4): text, search, number, vector and angle fields, the
// enum and reference fields, the colour swatch, the asset slot and the path field, with the field marks (widget.h).
//
// A field is painted by the kit until it is activated (graft 4). A click anywhere on it (its padding and icon
// included), or keyboard activation while it has the navigation focus, starts an edit: ImGui's TempInputText then edits
// the kit context's one shared buffer over the field's whole rectangle, with ImGui's own frame made invisible and the
// text where the kit draws it, so ImGui takes every click the field does (one on the padding or the icon puts the caret
// at the nearer end of the text). The field reports what happened in an edit_result (widget.h): 'started' in the frame
// the edit begins, 'changed' in each frame its text changes, then 'committed' (the value was written) or 'cancelled'
// (Escape, the same text, or a number that cannot be read) in the frame it ends. Enter commits, Escape cancels, a click
// elsewhere commits, and so does the field losing its text area. A field that another one drawn earlier in the frame
// takes the edit from collects its final text the next time it is drawn (the one-slot pending commit, phase 0 memo),
// compared with the text its edit started from. An undo step is one edit, from 'started' to 'committed': only a drag
// writes its value more than once, and drag_of_frame() (widget.h) names it. A field narrower than its padding shows no
// text and starts no text edit.
//
// A field's ImGui id is its hidden label's, "##<key>" (field_id(key)): InputTextEx rehashes the label it is given, so
// the field and its edit share that id, and the frame record keeps the field under that label. The value is written
// only on a commit; while a number field is dragged its value changes live (each frame reports 'changed'), and the
// drag ends committed, or cancelled when it ends where it started or on Escape, which puts the start value back. A
// keyboard tweak (Space, then the arrows) is such a drag; Enter during it opens the text edit as the same transaction
// (one 'started', one end), whose Escape puts the tweak's start value back.
//
// Number fields edit the shortest text that reads back exactly (std::to_chars) and parse with std::from_chars, never
// ImGui's TempInputScalar, which applies every keystroke and loses precision on Escape (phase 0 memo, correction 1).
// Integer fields keep their values in 64-bit integers throughout, never in a double. Infinities and NaN are spelt
// "inf", "-inf" and "nan" (10_core.md C15). Main thread, inside an ImGui frame and window, with a current kit context.
//
// A number field takes a sum as well: numbers with + - * / between them, brackets, spaces and signs ("350 + 200",
// "-(2 + 3) * 4"), * and / before + and -. Only what the text says counts, so "+200" is the number 200. The dash U+2014
// stands for the value the field holds, "— - 5" for 5 less than that; alone it changes nothing. The edit of a field
// marked MIXED starts from it, all selected. The limits hold the result, and an integer field rounds it to the nearest
// whole number, halves away from zero. A sum that cannot be read, divides by zero or ends outside the field's type is
// refused as any text that is no number.

namespace conjure::editor::kit {

    struct hsv_colour;

    /*-----------------------------------------------------------------------*/
    // Marks and sizes

    // field_mark_flags (PERSISTED, INVALID, READ_ONLY, MIXED) is in widget.h, which dropdowns share.

    /// <summary>
    /// Paints the MIXED mark of a field whose selected values differ: a dash of ICON_TINY across, LINE_WIDTH thick, in
    /// 'colour' at the start of 'textArea', centred on its height (the baked fonts have no em dash). Nothing for an
    /// empty area. For fields a module draws itself, so they show mixed values as the kit's do.
    /// </summary>
    CONJURE_API void paint_mixed_mark(const painter &paint, const rect &textArea, colour_token colour);

    /// <summary>
    /// A field's outer height (3.16.12: 26 and 22, without the mockup's extra pixels): REGULAR 26 (the entity name,
    /// the search field), SMALL 22 (property values, the console filter).
    /// </summary>
    enum class field_height : u8 {
        SMALL = 0,
        REGULAR
    };

    /// <summary>
    /// A field height in pixels at the tokens' scale.
    /// </summary>
    [[nodiscard]] CONJURE_API f32 height_of(field_height height, const token_set &tokens) noexcept;

    /*-----------------------------------------------------------------------*/
    // Text and search fields

    /// <summary>
    /// A one-line text field (.fld): sunken fill, controlLine edge, radius RADIUS_FIELD, PAD_FIELD inside; its text in
    /// 'role' and strong, the placeholder in faint while it is empty.
    /// </summary>
    struct text_field_props {
        std::string_view placeholder = {};
        type_role role = type_role::BODY;       // MONO for values and paths, TITLE for the entity name
        std::optional<type_role> placeholderRole = std::nullopt;    // the placeholder's role, at rest and while an
                                                                    // edit is empty; nullopt: 'role' (a path field's
                                                                    // sentence in BODY beside a filter's)
        field_height height = field_height::SMALL;
        field_mark_flags marks = field_mark_flags::NONE;
        f32 width = 0.0f;                       // at the cursor: 0 takes the width left on the line
        corner_flags corners = corner_flags::ALL;
        bool takeFocus = false;                 // start the edit in this frame (see text_field)
        bool live = false;                      // 'value' follows the edit's text as it is typed, each change also
                                                // reported as 'changed', and keeps it when the edit ends; Escape puts
                                                // back the text from before the edit, also reported as 'changed' (a
                                                // filter that narrows a list while it is typed)
        bool unbounded = false;                 // a text of any length: the edit grows its buffer as it is typed or
                                                // pasted, where a field otherwise holds 1 KiB (the AI session's
                                                // request)
        std::string_view suffix = {};           // shown in faint straight after the text at rest, hidden while it is
                                                // edited: no part of 'value' nor of the frame record (the folder a new
                                                // project's name adds to its location)
    };

    /// <summary>
    /// A text field's size: 'width' (0 when it fills) by its height. Pure.
    /// </summary>
    [[nodiscard]] CONJURE_API math::vec2 measure(
      const text_field_props &props,
      const text_metrics &metrics,
      const token_set &tokens
    );

    /// <summary>
    /// A text field (widget_kind::TEXT_FIELD) editing 'value', which changes only on a commit. A value longer than the
    /// shared edit buffer holds (1 KiB with its terminating zero) is cut at a character boundary and edited read-only,
    /// with a warning in the log: it can be selected and copied, never changed, so a cut value is never written back;
    /// typing or pasting past it inserts nothing. With props.unbounded the edit takes a text of any length instead.
    /// props.takeFocus starts its edit in this frame with the whole text selected and the keyboard focus on the field,
    /// as keyboard navigation would, unless it is being edited already, disabled or without a text area: a dialog's
    /// first field takes it in the frame the dialog appears (modal_dialog::appearing), also while ImGui still hides
    /// that new window.
    /// </summary>
    [[nodiscard]] CONJURE_API edit_result text_field(
      std::string_view key,
      std::string &value,
      const text_field_props &props = {},
      const std::optional<rect> &bounds = std::nullopt
    );

    /// <summary>
    /// A search field: a text field with a leading icon (12 px search in faint), PAD_SEARCH inside, GAP_ROW after the
    /// icon and radius RADIUS_CONTROL. Without an icon it is the console's filter.
    /// </summary>
    struct search_field_props {
        std::string_view placeholder = {};
        std::string_view icon = "search";
        field_height height = field_height::REGULAR;
        field_mark_flags marks = field_mark_flags::NONE;
        f32 width = 0.0f;
        bool takeFocus = false;                 // start the edit in this frame (text_field_props::takeFocus)
        bool live = false;                      // 'value' follows the edit as it is typed (text_field_props::live)
    };

    /// <summary>
    /// A search field's size: 'width' (0 when it fills) by its height. Pure.
    /// </summary>
    [[nodiscard]] CONJURE_API math::vec2 measure(
      const search_field_props &props,
      const text_metrics &metrics,
      const token_set &tokens
    );

    /// <summary>
    /// A search field (widget_kind::SEARCH_FIELD) editing 'value'.
    /// </summary>
    [[nodiscard]] CONJURE_API edit_result search_field(
      std::string_view key,
      std::string &value,
      const search_field_props &props = {},
      const std::optional<rect> &bounds = std::nullopt
    );

    /*-----------------------------------------------------------------------*/
    // Number fields

    /// <summary>
    /// A number field: a field in MONO whose value drags (DragBehavior: 'speed' per pixel, clamped to 'minimum' and
    /// 'maximum') and edits as text. A click without a drag, a double click, Ctrl+click or keyboard activation (Enter)
    /// starts the text edit. 'decimals' fixes the shown digits (-1: the shortest text that reads back exactly).
    ///
    /// A field joined after the control on its left ('joinedLeft', with 'corners' RIGHT, its rectangle overlapping
    /// the control's by LINE_WIDTH: the toolbar's Snap and its step) leaves the edge they share to that control, so the
    /// shared edge keeps the control's colour in every state of the field and a disabled field never draws its dimmed
    /// edge over a live control's; the field's other three sides are its own, dimmed while it is disabled (3.16.12).
    /// Join a field only after a control that is enabled whenever the field is.
    ///
    /// A field with a 'track' and two finite limits in order (for whole numbers: with two of them between the limits)
    /// is also a slider. Its value stands at the left, and a line with a knob right of it runs from one limit to the
    /// other (arrange_number_track): a filled part and a small knob in accent, a larger one in strong while hovered or
    /// held. A press on the track puts the knob there and drags it, one on the knob only takes hold of it, and Left and
    /// Right step the value while the keyboard is on the field. The value it writes has no more digits than a pixel
    /// tells apart, and lies within the limits. The pointer stays in sight, unlike in a scrub. The rest is the plain
    /// field's: a click on the value types, a drag from it scrubs, and one drag is one edit that Escape undoes. A value
    /// beyond a limit is shown as it is, with the knob at that end. The track goes while the field is typed in, on a
    /// read-only field, and where it is too narrow for the value and a track, which leaves the plain field.
    /// </summary>
    struct number_field_props {
        f64 speed = 0.01;
        f64 minimum = -std::numeric_limits<f64>::infinity();
        f64 maximum = std::numeric_limits<f64>::infinity();
        i32 decimals = -1;
        field_height height = field_height::SMALL;
        field_mark_flags marks = field_mark_flags::NONE;
        f32 width = 0.0f;
        corner_flags corners = corner_flags::ALL;
        bool joinedLeft = false;                // the edge shared with the control on its left is that control's
        std::string_view unit = {};             // after the value at rest, in MONO muted, a space apart ("13 px"; the
                                                // degree sign joins it: "90°"), only where the value, the space and
                                                // the unit fit (the value is never cut for it); never part of the
                                                // text an edit starts from, and may be typed after a number
        bool rounded = false;                   // a float at rest shows to at most three decimals, and fewer where it
                                                // is narrow (rounded_number); an edit starts from its whole text
        i32 dragDecimals = -1;                  // optional minimum drag precision, independent of the text edit
        bool track = false;                     // a slider from minimum to maximum beside the value, where both are
                                                // finite and in order
        bool takeFocus = false;                 // open the text editor, on the first component of a vector
    };

    /// <summary>
    /// A number field's size: 'width' (0 when it fills) by its height. Pure.
    /// </summary>
    [[nodiscard]] CONJURE_API math::vec2 measure(
      const number_field_props &props,
      const text_metrics &metrics,
      const token_set &tokens
    );

    /// <summary>
    /// A number field (widget_kind::NUMBER_FIELD) over a 64-bit float.
    /// </summary>
    [[nodiscard]] CONJURE_API edit_result number_field(
      std::string_view key,
      f64 &value,
      const number_field_props &props = {},
      const std::optional<rect> &bounds = std::nullopt
    );

    /// <summary>
    /// A number field over a 32-bit float: its text is the float's shortest exact text ("0.9", not 0.8999999761...).
    /// </summary>
    [[nodiscard]] CONJURE_API edit_result number_field(
      std::string_view key,
      f32 &value,
      const number_field_props &props = {},
      const std::optional<rect> &bounds = std::nullopt
    );

    /// <summary>
    /// A number field over a 64-bit integer: it drags in whole steps and accepts only integer text, held within the
    /// limits' whole numbers (the least at or above 'minimum', the greatest at or below 'maximum'; an infinite or NaN
    /// limit is no limit). Digits are read exactly, so every value of the type is reached; a number written with a
    /// point or an exponent must be whole and below 2^53 in size, where a double still names one integer. So must
    /// every number of a sum be, the field's own value and the result included, but for being whole.
    /// </summary>
    [[nodiscard]] CONJURE_API edit_result number_field(
      std::string_view key,
      i64 &value,
      const number_field_props &props = {},
      const std::optional<rect> &bounds = std::nullopt
    );

    /// <summary>
    /// A number field over a 32-bit integer (as the 64-bit one, within i32's range: a value beyond it is refused).
    /// </summary>
    [[nodiscard]] CONJURE_API edit_result number_field(
      std::string_view key,
      i32 &value,
      const number_field_props &props = {},
      const std::optional<rect> &bounds = std::nullopt
    );

    /// <summary>
    /// A number field over a 64-bit unsigned integer (the u64 fields the inspector draws): as the 64-bit signed one,
    /// over 0 to 2^64 - 1, kept in unsigned integers throughout. A number below zero is refused, and so is a value past
    /// the type.
    /// </summary>
    [[nodiscard]] CONJURE_API edit_result number_field(
      std::string_view key,
      u64 &value,
      const number_field_props &props = {},
      const std::optional<rect> &bounds = std::nullopt
    );

    /// <summary>
    /// The text a number field shows and starts its edit from: "inf", "-inf" and "nan" for those values, otherwise the
    /// value with 'decimals' digits after the point (at most 17), or with -1 the shortest text that reads back exactly
    /// ('single': as a 32-bit float, rounded to the nearest one, so a value past its range shows as "inf" or "-inf").
    /// A fixed-decimals text longer than 'buffer' falls back to scientific notation with the same decimals
    /// ("1.00e+300"), so every value's text fits 25 bytes. Writes into 'buffer' and returns the part written (empty
    /// only in a smaller buffer the text does not fit).
    /// </summary>
    [[nodiscard]] CONJURE_API std::string_view format_number(
      f64 value,
      i32 decimals,
      bool single,
      std::span<char> buffer
    ) noexcept;

    /// <summary>
    /// Parses a plain number as a number field reads it: surrounding spaces are ignored and one leading '+' accepted
    /// (never before a sign or a space); "inf", "-inf", "infinity" and "nan" (any case) are the special values. nullopt
    /// for anything else, a sum included.
    /// </summary>
    [[nodiscard]] CONJURE_API std::optional<f64> parse_number(std::string_view text) noexcept;

    /// <summary>
    /// The text a 'rounded' number shows at rest in 'width' pixels: at most three decimals without trailing zeros
    /// ("0.722", "0.5", "1"), or as few as fit, a number below 1 losing its leading zero last (".72"). A value that is
    /// not finite, and one that fits no way, keeps format_number's text. Writes into 'buffer', 32 bytes or more.
    /// </summary>
    [[nodiscard]] CONJURE_API std::string_view rounded_number(
      f64 value,
      f32 width,
      const text_metrics &metrics,
      std::span<char> buffer
    );

    /// <summary>
    /// Where the track of a number field placed at 'bounds' runs (number_field_props::track, pure): from the middle of
    /// the knob at the minimum to its middle at the maximum, as high as its line. Fields of one width start their
    /// tracks 60 px in, whatever their value, and only a 'textWidth' (the widest text of the limits and of the values
    /// between them) that needs more room moves the start. It ends PAD_CONTROL before the field's edge: 120 px of a
    /// 190 px field. Empty where less than 40 px would be left. All at 100 %.
    /// </summary>
    [[nodiscard]] CONJURE_API rect arrange_number_track(
      const rect &bounds,
      f32 textWidth,
      const token_set &tokens
    ) noexcept;

    /*-----------------------------------------------------------------------*/
    // Vector fields

    /// <summary>
    /// What a vector field's components are tagged with: AXES "X", "Y", "Z", "W" (a position, a size), on the axis
    /// colours with W in muted; CHANNELS, a thin line in red, green, blue and muted before each number and no letter
    /// (a colour's channels always read in this order, owner 2026-12-27); RECT "X", "Y", "W", "H" (a rectangle as its
    /// corner and size, the mockup's UV rect: 3.16.12; a value stored as two corners is converted to that first), X
    /// and Y on their axis colours, the width and height in muted; NONE, no tags (a matrix row), its components plain
    /// fields GAP_ROW apart.
    /// </summary>
    enum class vector_tags : u8 {
        AXES = 0,
        CHANNELS,
        NONE,
        RECT
    };

    /// <summary>
    /// The width of the coloured line before each number of a colour (vector_tags::CHANNELS), in pixels at 100 %.
    /// </summary>
    inline constexpr f32 COLOUR_LINE_WIDTH = 4.0f;

    /// <summary>
    /// A vector field: one number field per component, each joined to its axis tag (.ax: AXIS_TAG_WIDTH 15 wide, radius
    /// RADIUS_FIELD on its outer side, AXIS text in axisText on the axis colour; 3.16.12: the tag and its field touch),
    /// the components GAP_VECTOR apart, a little air between them (owner 2026-12-27; they abutted before). X, Y and Z
    /// take the axis colours; a fourth, W, takes muted.
    /// </summary>
    struct vector_field_props {
        // Every component's; its width and corners are the vector field's own.
        number_field_props number = {};
        // Every component's (the Position row's persisted fields).
        field_mark_flags marks = field_mark_flags::NONE;
        f32 width = 0.0f;                       // at the cursor: 0 takes the width left on the line
        vector_tags tags = vector_tags::AXES;
        u8 mixed = 0;                           // component k shows MIXED when bit k is set (marks' MIXED: every one)
        u8 persisted = 0;                       // component k shows PERSISTED when bit k is set (marks' PERSISTED:
                                                // every one): a pinned component of a value pinned in part
        u8 *editedAxes = nullptr;               // optional output mask of changed or committed components
    };

    /// <summary>
    /// A vector field's size: 'width' (0 when it fills) by its components' height. Pure.
    /// </summary>
    [[nodiscard]] CONJURE_API math::vec2 measure(
      const vector_field_props &props,
      const text_metrics &metrics,
      const token_set &tokens
    );

    /// <summary>
    /// Where each component's tag and field land in a vector field of 'components' (2 to 4) placed at 'bounds' (pure):
    /// boxes 2k and 2k + 1 of the row are component k's tag and field, the components GAP_VECTOR apart and the fields
    /// taking what the tags leave. At 197 px a vector of three gives 15 px tags and 48 px fields, a colour picker's
    /// channels; at 218 px, 55 px fields. With vector_tags::CHANNELS a tag box is COLOUR_LINE_WIDTH wide. With
    /// vector_tags::NONE every tag box is empty at its field's start, the field takes the whole component and the
    /// components lie GAP_ROW apart.
    /// </summary>
    [[nodiscard]] CONJURE_API row_arrangement arrange_vector(
      usize components,
      const rect &bounds,
      const token_set &tokens,
      vector_tags tags = vector_tags::AXES
    );

    /// <summary>
    /// A vector field (widget_kind::VECTOR_FIELD; its components are NUMBER_FIELD widgets keyed "x", "y", "z", "w"
    /// under the field's key) over 2 to 4 floats; the components' results joined (any started, changed, committed,
    /// cancelled). Asserts on another component count; in a build without asserts it draws nothing.
    /// </summary>
    [[nodiscard]] CONJURE_API edit_result vector_field(
      std::string_view key,
      std::span<f32> values,
      const vector_field_props &props = {},
      const std::optional<rect> &bounds = std::nullopt
    );

    /*-----------------------------------------------------------------------*/
    // Angle fields

    /// <summary>
    /// The unit an angle field shows after its values: the degree sign, U+00B0 (in the baked Latin-1 range).
    /// </summary>
    inline constexpr std::string_view ANGLE_UNIT = "\xC2\xB0";

    /// <summary>
    /// An angle field: angles in degrees (a rotation's Euler angles, a camera's field of view), dragged 'speed' degrees
    /// per pixel and shown with ANGLE_UNIT after each value where it fits. The caller converts to and from radians or
    /// a quaternion: the field keeps no state of its own.
    /// </summary>
    struct angle_field_props {
        f64 speed = 0.5;
        f64 minimum = -std::numeric_limits<f64>::infinity();
        f64 maximum = std::numeric_limits<f64>::infinity();
        i32 decimals = -1;
        field_height height = field_height::SMALL;
        field_mark_flags marks = field_mark_flags::NONE;
        u8 mixed = 0;                           // as vector_field_props::mixed
        f32 width = 0.0f;                       // at the cursor: 0 takes the width left on the line
        bool rounded = false;                   // show up to three decimals at rest, as in number_field_props
        u8 *editedAxes = nullptr;               // as vector_field_props::editedAxes
    };

    /// <summary>
    /// An angle field's size: 'width' (0 when it fills) by its height. Pure.
    /// </summary>
    [[nodiscard]] CONJURE_API math::vec2 measure(
      const angle_field_props &props,
      const text_metrics &metrics,
      const token_set &tokens
    );

    /// <summary>
    /// An angle field over 1 to 4 angles in degrees: one angle is a NUMBER_FIELD keyed 'key'; two to four are a vector
    /// field with axis tags (VECTOR_FIELD, its components keyed "x", "y", "z", "w"). The components' results joined.
    /// Asserts on another count; in a build without asserts it draws nothing.
    /// </summary>
    [[nodiscard]] CONJURE_API edit_result angle_field(
      std::string_view key,
      std::span<f32> degrees,
      const angle_field_props &props = {},
      const std::optional<rect> &bounds = std::nullopt
    );

    /*-----------------------------------------------------------------------*/
    // Enum fields

    /// <summary>
    /// An enum field (an enum property, 3.16.12: with a chevron): a dropdown in the FIELD look showing the selected
    /// name (BODY strong), which opens a popup list of 'names' under it. A selection past the names shows
    /// 'placeholder' in faint (a value no enumerator has). A name 'enabled' marks false is greyed in the list and
    /// cannot be chosen there; selected, it still shows as the value, in the field's normal look. Its marks are the
    /// fields': the persisted edge and ring, the error edge, READ_ONLY's clear fill and muted name (it then opens
    /// nothing) and MIXED's dash.
    /// </summary>
    struct enum_field_props {
        std::span<const std::string_view> names = {};
        std::span<const bool> enabled = {};     // whether each name can be chosen, in names' order; empty or shorter
                                                // leaves the rest enabled; extra entries are ignored
        std::string_view placeholder = {};
        field_height height = field_height::SMALL;
        field_mark_flags marks = field_mark_flags::NONE;
        f32 width = 0.0f;                       // at the cursor: 0 takes the width left on the line
    };

    /// <summary>
    /// An enum field's size: 'width' (0 when it fills) by its height. Pure.
    /// </summary>
    [[nodiscard]] CONJURE_API math::vec2 measure(
      const enum_field_props &props,
      const text_metrics &metrics,
      const token_set &tokens
    );

    /// <summary>
    /// An enum field (widget_kind::DROPDOWN; its list is a popup_list keyed "list" under the field's key) choosing
    /// 'selected'. A press (or Enter, Space) opens the list, which opens on the selected row, drawn selected, scrolled
    /// into view and with the keyboard on it; a row chosen writes its index and reports started and committed in that
    /// frame (one undo entry). Choosing the selected row again changes and reports nothing, but on a MIXED field, whose
    /// selection holds other values too, where it commits the value for all; Escape or a click outside changes and
    /// reports nothing. A name props.enabled marks false is a disabled row (popup_list): it never writes or reports
    /// anything, and when it is the selected one the list opens without the selected look, the keyboard (in view) on
    /// the enabled name nearest it, and the selected row in view too while that name is less than half the list's
    /// visible rows away. Disabled or READ_ONLY the field never opens.
    /// </summary>
    [[nodiscard]] CONJURE_API edit_result enum_field(
      std::string_view key,
      usize &selected,
      const enum_field_props &props,
      const std::optional<rect> &bounds = std::nullopt
    );

    /*-----------------------------------------------------------------------*/
    // Reference fields

    /// <summary>
    /// A reference field (an entity reference): a text field with a leading ICON in muted (an entity type's icon)
    /// that shows 'display' (the referenced entity's name, BODY) at rest, or the value itself when 'display' is empty,
    /// or 'placeholder' in faint when the value is empty too ("None"). An edit edits the value itself (the guid or
    /// path the caller resolves): what an edit starts from is the value, never the display. A value that resolves to
    /// nothing is the caller's INVALID mark.
    /// </summary>
    struct reference_field_props {
        std::string_view icon = {};             // an icon name of the kit's registry ("entity.scene"); empty: none
        std::string_view display = {};
        std::string_view placeholder = {};
        type_role role = type_role::BODY;       // the value's role while it is edited or shown itself (MONO for guids)
        field_height height = field_height::SMALL;
        field_mark_flags marks = field_mark_flags::NONE;
        f32 width = 0.0f;                       // at the cursor: 0 takes the width left on the line
    };

    /// <summary>
    /// A reference field's size: 'width' (0 when it fills) by its height. Pure.
    /// </summary>
    [[nodiscard]] CONJURE_API math::vec2 measure(
      const reference_field_props &props,
      const text_metrics &metrics,
      const token_set &tokens
    );

    /// <summary>
    /// A reference field (widget_kind::TEXT_FIELD under its hidden label, as a text field) editing 'value'.
    /// </summary>
    [[nodiscard]] CONJURE_API edit_result reference_field(
      std::string_view key,
      std::string &value,
      const reference_field_props &props = {},
      const std::optional<rect> &bounds = std::nullopt
    );

    /*-----------------------------------------------------------------------*/
    // Colour swatch and asset slot

    /// <summary>
    /// How far a disabled colour swatch, or a disabled asset slot's thumbnail, moves its value towards panel: half
    /// way, as the disabled edge moves controlLine (DISABLED_LINE_MIX), so it recedes with the rest of a disabled
    /// column while its colour stays recognisable (3.16.12). Only the colour moves: the value's alpha is kept, so a
    /// transparent value is drawn as nothing, enabled or not.
    /// </summary>
    inline constexpr f32 DISABLED_SWATCH_MIX = 0.5f;

    /// <summary>
    /// How far inside its frame a READ_ONLY colour swatch draws its value, in pixels at 100 % (scaled and rounded as
    /// the metrics are): a chip in a clear frame, as a read-only field shows its text without the sunken well, where an
    /// editable swatch is filled with its value to its edge (3.16.12).
    /// </summary>
    inline constexpr f32 READ_ONLY_SWATCH_INSET = 3.0f;

    /// <summary>
    /// A colour swatch: 22 tall, radius RADIUS_FIELD, filled with the value (data, not a token) over a 1 px edge.
    /// Disabled, the value is drawn moved DISABLED_SWATCH_MIX towards panel, its alpha kept, inside a DISABLED_LINE
    /// edge. MIXED, it is a sunken box with the mixed dash instead of a value. READ_ONLY, the value is a chip
    /// READ_ONLY_SWATCH_INSET inside a clear frame. 'alpha' and 'hdr' are the colour picker's (colour_picker.h): what
    /// the value may hold. A float colour is HDR only where its field says so: by default its channels lie in 0 to 1,
    /// and its picker has the hex field and holds the channels there (3.16.12).
    /// </summary>
    struct colour_swatch_props {
        field_mark_flags marks = field_mark_flags::NONE;
        f32 width = 0.0f;                       // at the cursor: 0 takes the width left on the line
        bool alpha = true;                      // the picker edits the alpha (false: the colour stays as opaque as it
                                                // is: a theme role a rule reads, a vec3 colour)
        bool hdr = false;                       // float channels only: they may lie past 1 and below 0 (an HDR
                                                // colour, a field whose attributes allow it), edited unclamped and
                                                // shown at its hue (shown_hdr_colour); false holds them to 0 to 1
    };

    /// <summary>
    /// The width of one channel in a colour picker, its tag and its field, in pixels at 100 %: a component of a vector
    /// field of three at 197 px. A picker is as wide as four of them GAP_VECTOR apart (264).
    /// </summary>
    inline constexpr f32 COLOUR_CHANNEL_WIDTH = 63.0f;

    /// <summary>
    /// How fast a float channel drags in a colour picker, per pixel.
    /// </summary>
    inline constexpr f64 COLOUR_CHANNEL_SPEED = 0.005;

    /// <summary>
    /// A colour swatch's size: 'width' (0 when it fills) by CONTROL_TINY (22). Pure.
    /// </summary>
    [[nodiscard]] CONJURE_API math::vec2 measure(
      const colour_swatch_props &props,
      const text_metrics &metrics,
      const token_set &tokens
    );

    /// <summary>
    /// The drag and drop payload a colour swatch carries to another: four f32, red, green, blue and alpha, 0 to 1 for
    /// an 8-bit colour, the channels themselves for float ones (an HDR colour's past 1; alpha 1 for an RGB colour).
    /// </summary>
    inline constexpr std::string_view COLOUR_DRAG_PAYLOAD = "conjure.kit.colour";

    /// <summary>
    /// The keys of a colour swatch's context menu items (under the swatch's key).
    /// </summary>
    inline constexpr std::string_view COPY_HEX_ITEM = "copy_hex";
    inline constexpr std::string_view PASTE_HEX_ITEM = "paste_hex";

    /// <summary>
    /// A colour swatch (widget_kind::COLOUR_SWATCH) over an 8-bit colour. Pressed (or Enter, Space), it opens its
    /// popup ("picker" under the swatch's key), the colour picker (colour_picker.h, keyed "colour" in the popup) with
    /// the value it opened on as its before chip: every change is written live, one edit (and one undo step) per drag,
    /// typed field or chip press. Escape closes the popup and puts back the value it opened on (one more edit, reported
    /// started and committed in that frame, when the value had changed); a click outside closes it and keeps the
    /// value. The popup is laid out in ImGui's popup window, never by a strip or group the swatch is in. Dragged, the
    /// swatch carries its colour (COLOUR_DRAG_PAYLOAD, its hex under the pointer) to another swatch, which writes it
    /// when it is dropped there (the alpha only with props.alpha), its accent edge showing while the colour hovers it;
    /// the right button opens its context menu ("menu" under its key): Copy hex puts "#rrggbb" ("#rrggbbaa" while
    /// translucent) on the clipboard, Paste hex writes a hex the clipboard holds. A drop and a paste are each one edit,
    /// started and committed in that frame. The parts' results joined. Disabled, READ_ONLY or MIXED it opens no
    /// picker; disabled or READ_ONLY it takes no drop and no paste; MIXED it carries and copies nothing (it has no
    /// one colour).
    /// </summary>
    [[nodiscard]] CONJURE_API edit_result colour_swatch(
      std::string_view key,
      theme_colour &value,
      const colour_swatch_props &props = {},
      const std::optional<rect> &bounds = std::nullopt
    );

    /// <summary>
    /// A colour swatch over 3 (RGB) or 4 (RGBA) float channels (a vec3 or vec4 colour property): the swatch shows the
    /// channels clamped to 0 to 1 (a channel that is not finite as 0, an RGB colour opaque), an HDR one (props.hdr)
    /// its colour at its hue (shown_hdr_colour), and its picker edits them as the 8-bit swatch's does, with the hex
    /// field and the channels held to 0 to 1, or unclamped and without hex with props.hdr (HDR values stay: the
    /// picker's area keeps a colour's intensity past 1), its channels COLOUR_CHANNEL_SPEED per pixel. props.hdr as the
    /// picker opens holds while it is up, so a caller that decides it from the value never changes the picker under a
    /// drag. Its hex (the drag's chip, Copy hex) spells what it shows. A colour dropped on a swatch that is not HDR is
    /// divided by its intensity first, so it keeps its hue (shown_hdr_colour), never each channel clamped. Asserts on
    /// another channel count; in a build without asserts it draws nothing.
    /// </summary>
    [[nodiscard]] CONJURE_API edit_result colour_swatch(
      std::string_view key,
      std::span<f32> channels,
      const colour_swatch_props &props = {},
      const std::optional<rect> &bounds = std::nullopt
    );

    /// <summary>
    /// The 8-bit colour a swatch of float channels shows: each channel clamped to 0 to 1 and rounded (one that is not
    /// finite counts as 0), alpha 255 for three channels. Pure.
    /// </summary>
    [[nodiscard]] CONJURE_API theme_colour shown_colour(std::span<const f32> channels) noexcept;

    /// <summary>
    /// The 8-bit colour an HDR colour of float channels shows (its swatch, its picker's chips and alpha strip): the
    /// colour divided by its intensity, its largest finite red, green or blue past 1 (1 otherwise), then as
    /// shown_colour, so a colour brighter than white shows its hue and saturation, never a hue each channel's clamp
    /// makes ((2.4, 1.2, 0.36) is orange, #ff8026, not the yellow #ffff5c). The alpha is not divided. Pure.
    /// </summary>
    [[nodiscard]] CONJURE_API theme_colour shown_hdr_colour(std::span<const f32> channels) noexcept;

    /// <summary>
    /// A colour field: a number field per channel, 0 to 1, joined to its R, G, B or A tag, then the colour's swatch,
    /// a square that opens the colour picker (owner 2026-12-27). A colour without an alpha has no A. Each number shows
    /// rounded to what its field holds (number_field_props::rounded). 'alpha' and 'hdr' are the swatch's: 'hdr' lifts
    /// the channels' limits too.
    /// </summary>
    struct colour_field_props {
        field_mark_flags marks = field_mark_flags::NONE;
        f32 width = 0.0f;                       // at the cursor: 0 takes the width left on the line
        bool alpha = true;                      // false: four channels show three and keep their alpha
        bool hdr = false;                       // the channels may lie past 1 and below 0
        u8 mixed = 0;                           // as vector_field_props::mixed, in the displayed form
        u8 *editedAxes = nullptr;               // as vector_field_props::editedAxes
        hsv_colour *editedHsv = nullptr;        // preserve hue when editing a grey or black primary colour
    };

    /// <summary>
    /// The key of a colour field's swatch, under the field's key.
    /// </summary>
    inline constexpr std::string_view COLOUR_FIELD_SWATCH_KEY = "swatch";

    /// <summary>
    /// A colour field's size: 'width' (0 when it fills) by CONTROL_TINY (22). Pure.
    /// </summary>
    [[nodiscard]] CONJURE_API math::vec2 measure(
      const colour_field_props &props,
      const text_metrics &metrics,
      const token_set &tokens
    );

    /// <summary>
    /// A colour field over 3 (RGB) or 4 (RGBA) float channels: a vector_field keyed 'key' with channel tags, and a
    /// colour_swatch (COLOUR_FIELD_SWATCH_KEY) GAP_VECTOR after it. The parts' results joined. A field too narrow for
    /// both gives the swatch its room first. Asserts on another channel count; in a build without asserts it draws
    /// nothing.
    /// </summary>
    [[nodiscard]] CONJURE_API edit_result colour_field(
      std::string_view key,
      std::span<f32> channels,
      const colour_field_props &props = {},
      const std::optional<rect> &bounds = std::nullopt
    );

    /// <summary>
    /// The size of an asset slot's icon in pixels at 100 % (scaled and rounded as a metric): a third of the 48 the
    /// "tile.*" icons are drawn on, so their edges fall on whole pixels.
    /// </summary>
    inline constexpr f32 ASSET_SLOT_ICON = 16.0f;

    /// <summary>
    /// Interaction with a searchable slot. The caller supplies the current state, including whether there is a
    /// reference (even a broken one) and whether a name can be revealed. The slot reports pick or reveal on press.
    /// Clearing returns a whole edit and empties the string, including for an object represented by a numeric id.
    /// </summary>
    struct asset_slot_actions {
        bool preview = false;       // a double-size square, including when empty
        bool object = false;        // an object with an icon and a name instead of a thumbnail and text entry
        bool revealName = false;    // the name reveals, the arrow opens the picker
        bool assigned = false;
        bool open = false;
        std::function<u64()> picture = {};   // only requested when visible, 0 falls back to thumbnail or icon
        bool keepButtons = false;   // show disabled Choose and Clear in an inspection view
        bool pick = false;          // output
        bool reveal = false;        // output
        bool cleared = false;       // output, distinct from committing an empty text edit
    };

    /// <summary>
    /// An asset slot with a square preview or icon and a name field. An object uses just a dropdown and Clear.
    /// The thumbnail shows 'thumbnail' (a colour that stands for the asset) or, without one, a sunken square with
    /// 'icon' in it, the kind of the asset, or, faint while the value is empty, the kind the slot takes; disabled, it
    /// dims as a disabled colour swatch does. In a slot narrower than that the thumbnail takes the slot's width and
    /// the field none. The field shows 'display' (the asset's name where the value is its guid) at rest, or the value
    /// itself when 'display' is empty, as a reference field does: an edit edits the value, never the display.
    ///
    /// A tile or a row dragged from a view (dragged_tile) drops anywhere on the slot. The caller looks at what is
    /// dragged and says whether the slot takes it: with 'takesDrop' the DROP_LINE edge shows while it is over the
    /// slot; without, there is no edge and 'refusal', a short line that says why, shows under the dragged name.
    /// </summary>
    struct asset_slot_props {
        std::optional<theme_colour> thumbnail = std::nullopt;
        std::string_view icon = {};
        std::string_view display = {};
        std::string_view placeholder = {};
        field_mark_flags marks = field_mark_flags::NONE;
        f32 width = 0.0f;                       // at the cursor: 0 takes the width left on the line
        bool missing = false;                   // the asset is gone: 'asset.problem' in the square and the name at
                                                // rest in WARNING, whatever 'thumbnail' and 'icon' say
        bool takesDrop = false;                 // what is being dragged now may land here
        std::string_view refusal = {};          // why it may not; empty: nothing is said
        asset_slot_actions *actions = nullptr;  // optional picker and Clear controls
    };
    /// <summary>
    /// An asset slot's size is width (0 when it fills) by CONTROL_TINY (22), twice as tall with a preview. Pure.
    /// </summary>
    [[nodiscard]] CONJURE_API math::vec2 measure(
      const asset_slot_props &props,
      const text_metrics &metrics,
      const token_set &tokens
    );

    /// <summary>
    /// An asset slot (widget_kind::ASSET_SLOT; its text field is keyed "name" under the slot's key) editing the
    /// asset's name or path in 'value'. A drop it takes writes the payload dragged (the asset's uuid) into 'value' as
    /// one edit, started, changed and committed in the frame of the release, none when the value is that already, and
    /// moves the keyboard to the slot's window. Disabled or READ_ONLY it takes no drop and refuses none.
    /// </summary>
    [[nodiscard]] CONJURE_API edit_result asset_slot(
      std::string_view key,
      std::string &value,
      const asset_slot_props &props = {},
      const std::optional<rect> &bounds = std::nullopt
    );

    /*-----------------------------------------------------------------------*/
    // Path field

    /// <summary>
    /// A path field: a text field for a path (MONO, its placeholder a sentence in BODY) and a "..." button
    /// after it that asks the kit context's picker (kit_context::picker) for one. A path chosen there fills the field
    /// as a whole edit in one frame (started, changed and committed); a cancel leaves it. Without a picker, or when
    /// the marks hold READ_ONLY, the button is disabled and its tooltip says why.
    /// </summary>
    struct path_field_props {
        path_kind kind = path_kind::OPEN_FILE;
        std::string_view filterName = {};       // the dialog's file type ("Themes"); files only
        std::string_view extensions = {};       // its extensions without dots, a space apart ("json"); empty: any
        std::string_view folder = {};           // where the dialog opens; empty: a folder field's path, or the system's
        std::string_view placeholder = {};
        field_height height = field_height::SMALL;
        field_mark_flags marks = field_mark_flags::NONE;
        f32 width = 0.0f;                       // at the cursor: 0 takes the width left on the line
        bool takeFocus = false;                 // start the text's edit in this frame (text_field_props::takeFocus)
        bool live = false;                      // 'value' follows the edit as it is typed (text_field_props::live)
        std::string_view suffix = {};           // after the path at rest, in faint (text_field_props::suffix)
    };

    /// <summary>
    /// A path field editing 'value': its text field is keyed 'key' itself (kit::field_id(key)), its button "pick"
    /// under the key. The picker waits for the person, so the frame stands still while its dialog is up.
    /// </summary>
    [[nodiscard]] CONJURE_API edit_result path_field(
      std::string_view key,
      std::string &value,
      const path_field_props &props = {},
      const std::optional<rect> &bounds = std::nullopt
    );
}
