#include "conjure/editor/kit/catalogue.h"

#include <array>

// The widget catalogue's data (docs/design/04b_editor_widget_kit.md 3.16.9). tests/editor/kit/test_catalogue.cpp holds
// it to the widgets: every description draws its widget and records its kind and parts, every kind is described, and
// the props of a props struct (and the members of an item type) match its members one for one, in number, kind and
// default.

namespace conjure::editor::kit {

    namespace {

        using enum prop_kind;

        /*-------------------------------------------------------------------*/
        // Flags

        constexpr prop_flags FIXED = prop_flags::NONE;
        constexpr prop_flags BOUND = prop_flags::BINDABLE;
        constexpr prop_flags BOUND_NULLABLE = prop_flags::BINDABLE | prop_flags::NULLABLE;
        constexpr prop_flags FIXED_NULLABLE = prop_flags::NULLABLE;
        constexpr prop_flags TWO_WAY = prop_flags::BINDABLE | prop_flags::TWO_WAY;
        constexpr prop_flags EDITED =
          prop_flags::BINDABLE | prop_flags::TWO_WAY | prop_flags::ARGUMENT | prop_flags::REQUIRED;
        constexpr prop_flags GIVEN = prop_flags::BINDABLE | prop_flags::ARGUMENT | prop_flags::REQUIRED;
        constexpr prop_flags CHOSEN = prop_flags::ARGUMENT | prop_flags::REQUIRED;
        constexpr prop_flags OPTIONAL_ARGUMENT = prop_flags::ARGUMENT;

        /*-------------------------------------------------------------------*/
        // Enumeration and flag names

        constexpr std::array<std::string_view, 4> BUTTON_LOOKS = {"framed", "ghost", "dashed", "primary"};
        constexpr std::array<std::string_view, 4> CONTROL_HEIGHTS = {"regular", "small", "tiny", "large"};
        constexpr std::array<std::string_view, 4> ICON_BUTTON_SIZES = {"regular", "play", "header", "small"};
        constexpr std::array<std::string_view, 2> SEPARATOR_DIRECTIONS = {"vertical", "horizontal"};
        constexpr std::array<std::string_view, 2> DROPDOWN_LOOKS = {"button", "field"};
        constexpr std::array<std::string_view, 3> TEXT_ALIGNS = {"left", "centre", "right"};
        constexpr std::array<std::string_view, 2> FIELD_HEIGHTS = {"small", "regular"};
        constexpr std::array<std::string_view, 4> VECTOR_TAGS = {"axes", "channels", "none", "rect"};
        constexpr std::array<std::string_view, 2> PATH_KINDS = {"open_file", "pick_folder"};
        constexpr std::array<std::string_view, 4> CORNER_BITS = {
            "top_left", "top_right", "bottom_left", "bottom_right",
        };
        constexpr std::array<std::string_view, 4> FIELD_MARK_BITS = {"persisted", "invalid", "read_only", "mixed"};
        constexpr std::array<std::string_view, 3> TREE_DROP_BITS = {"before", "after", "inside"};
        constexpr std::array<std::string_view, 3> CONTEXT_TARGETS = {"item", "window", "none"};
        constexpr std::array<std::string_view, 2> LIST_LOOKS = {"log", "history"};
        constexpr std::array<std::string_view, 7> LOG_LEVELS = {
            "trace", "debug", "info", "warn", "err", "fatal", "off",
        };
        constexpr std::array<std::string_view, 2> OVERLAY_LOOKS = {"chip", "card"};
        constexpr std::array<std::string_view, 3> PICTURE_BACKDROPS = {"none", "viewport", "black"};
        constexpr std::array<std::string_view, 2> PICTURE_INPUTS = {"none", "surface"};
        constexpr std::array<std::string_view, 2> BAR_EDGES = {"top", "bottom"};
        constexpr std::array<std::string_view, 3> STRIP_SIZES = {"main", "sub", "tool"};
        constexpr std::array<std::string_view, 2> GROUP_LOOKS = {"plain", "segmented"};

        constexpr std::string_view ALL_CORNERS = "top_left|top_right|bottom_left|bottom_right";

        /*-------------------------------------------------------------------*/
        // Shared events

        constexpr std::array<event_desc, 1> PRESSED = {{
            {"pressed", "A click, or Enter or the gamepad's activation while it has the keyboard."},
        }};

        constexpr std::array<event_desc, 4> EDITED_EVENTS = {{
            {"started", "An edit began: a click, a drag, Enter or a typed character."},
            {"changed", "The edit's value changed (a typed character, a drag step)."},
            {"committed", "The edit ended with a new value: Enter, Tab or a click elsewhere."},
            {"cancelled", "The edit ended without one: Escape, or the same text."},
        }};

        /*===================================================================*/
        // Controls (controls.h)

        constexpr std::array<prop_desc, 15> BUTTON_PROPS = {{
            {"label", STRING, "", {}, BOUND, "The label (CONTROL)."},
            {"icon", ICON, "", {}, BOUND, "A leading icon; none when empty."},
            {"name", STRING, "", {}, BOUND, "The accessible name of a button without a label, recorded, never drawn."},
            {"detail", STRING, "", {}, BOUND, "Muted text after the label (\"Default\")."},
            {"shortcut", STRING, "", {}, FIXED, "A shortcut hint after the detail (\"F\"), faint at rest."},
            {"look", ENUM, "framed", BUTTON_LOOKS, FIXED, "A value button, borderless, dashed or the accent."},
            {"emphasis", TONE, "none", {}, FIXED, "A tone that recolours a framed or ghost button (the entity pin)."},
            {"height", ENUM, "regular", CONTROL_HEIGHTS, FIXED, "26, 24, 22 or 28 px at 100 %."},
            {"iconSize", METRIC, "icon", {}, FIXED, "The leading icon's size."},
            {"monoDetail", BOOL, "false", {}, FIXED, "The detail in MONO (a number)."},
            {"dropdown", BOOL, "false", {}, FIXED, "A trailing chevron."},
            {"compact", BOOL, "false", {}, FIXED, "8 px of padding instead of 10."},
            {"fill", BOOL, "false", {}, FIXED, "Takes the width left on the line, its content centred."},
            {"corners", FLAGS, ALL_CORNERS, CORNER_BITS, FIXED, "The rounded corners (left: joined to a field)."},
            {"open", BOOL, "false", {}, BOUND, "The opener of a popup that is up: an open dropdown's look."},
        }};

        constexpr std::array<prop_desc, 5> ICON_BUTTON_PROPS = {{
            {"icon", ICON, "", {}, BOUND, "The icon, centred."},
            {"label", STRING, "", {}, BOUND, "The accessible name, recorded and never drawn."},
            {"size", ENUM, "regular", ICON_BUTTON_SIZES, FIXED,
              "28 x 26, 34 x 26 (play), 22 x 22 (header) or 24 x 24 (small)."},
            {"iconSize", METRIC, "icon_large", {}, FIXED, "The icon's size."},
            {"iconColour", COLOUR_TOKEN, "text", {}, FIXED, "The icon's colour (play for the Play button)."},
        }};

        constexpr std::array<prop_desc, 8> TOGGLE_PROPS = {{
            {"icon", ICON, "", {}, BOUND, "The icon."},
            {"label", STRING, "", {}, BOUND, "The accessible name, or the label drawn after the icon with showLabel."},
            {"size", ENUM, "regular", ICON_BUTTON_SIZES, FIXED, "As an icon button's."},
            {"iconSize", METRIC, "icon_large", {}, FIXED, "The icon's size."},
            {"iconColour", COLOUR_TOKEN, "text", {}, FIXED, "The icon's colour while off."},
            {"emphasis", TONE, "accent", {}, FIXED, "The tone of the on look (play: the Play toggle, paused)."},
            {"on", BOOL, "false", {}, TWO_WAY, "On: the tone's soft fill; a press asks to turn it over."},
            {"showLabel", BOOL, "false", {}, FIXED, "Draws the label after the icon; the width then fits it."},
        }};

        constexpr std::array<prop_desc, 2> NAV_ROW_PROPS = {{
            {"label", STRING, "", {}, BOUND, "The page's name."},
            {"selected", BOOL, "false", {}, TWO_WAY, "The page shown now: the accent's soft fill."},
        }};

        constexpr std::array<prop_desc, 2> CHOICE_CARD_PROPS = {{
            {"label", STRING, "", {}, BOUND, "The choice's name, over its picture."},
            {"selected", BOOL, "false", {}, TWO_WAY, "The choice taken: an accent edge and a strong name."},
        }};

        constexpr std::array<prop_desc, 2> SEGMENT_ITEM_PROPS = {{
            {"icon", ICON, "", {}, BOUND, "The choice's icon; none when empty."},
            {"label", STRING, "", {}, BOUND, "Drawn without an icon, the accessible name with one."},
        }};

        constexpr std::array<item_desc, 1> SEGMENTED_ITEMS = {{
            {"segment_item", SEGMENT_ITEM_PROPS, "One choice: an icon, a label, or both."},
        }};

        constexpr std::array<prop_desc, 5> SEGMENTED_PROPS = {{
            {"items", LIST, "[]", {}, BOUND, "The choices (segment_item), in order."},
            {"selected", INTEGER, "0", {}, TWO_WAY, "The selected choice's index; one past the end selects none."},
            {"size", ENUM, "regular", ICON_BUTTON_SIZES, FIXED, "The size of an icon choice."},
            {"iconSize", METRIC, "icon_large", {}, FIXED, "The icons' size."},
            {"emphasis", TONE, "accent", {}, FIXED, "The selected choice's tone."},
        }};

        constexpr std::array<event_desc, 1> SEGMENTED_EVENTS = {{
            {"selected", "The index of the choice pressed."},
        }};

        constexpr std::array<prop_desc, 7> CHECKBOX_PROPS = {{
            {"label", STRING, "", {}, BOUND, "The label after the box; none when empty."},
            {"checked", BOOL, "false", {}, TWO_WAY, "The tick; a press asks to turn it over."},
            {"name", STRING, "", {}, FIXED, "The accessible name of a checkbox without a label, never drawn."},
            {"marks", FLAGS, "none", FIELD_MARK_BITS, BOUND, "The field marks (mixed: a faint dash)."},
            {"labelColour", COLOUR_TOKEN, "text", {}, BOUND, "The label's colour while the checkbox is enabled."},
            {"menuRow", BOOL, "false", {}, FIXED, "Inset the box and make the whole popup row clickable."},
            {"partly", BOOL, "false", {}, BOUND, "Some of the group it stands for is chosen: filled, with a dash."},
        }};

        constexpr std::array<prop_desc, 6> PIN_TOGGLE_PROPS = {{
            {"label", STRING, "", {}, BOUND, "The accessible name, recorded and never drawn."},
            {"icon", ICON, "", {}, FIXED, "Replaces both pins (the Persist table's remove); the pins when empty."},
            {"on", BOOL, "false", {}, TWO_WAY, "The filled pin; a press asks to turn it over."},
            {"partial", BOOL, "false", {}, BOUND, "Pins inside keep part of the target: the outline pin in persist."},
            {"covered", BOOL, "false", {}, BOUND, "A wider pin keeps the target: never pressed."},
            {"highlighted", BOOL, "false", {}, BOUND, "Drawn over a highlight band: the outline takes muted."},
        }};

        constexpr std::array<prop_desc, 2> BADGE_PROPS = {{
            {"text", STRING, "", {}, BOUND, "The text (BADGE)."},
            {"emphasis", TONE, "persist", {}, FIXED, "The pill's tone."},
        }};

        constexpr std::array<prop_desc, 2> DOT_PROPS = {{
            {"colour", COLOUR_TOKEN, "play", {}, BOUND, "The dot's colour (play: a change in play)."},
            {"diameter", METRIC, "dot", {}, FIXED, "The dot's size."},
        }};

        constexpr std::array<prop_desc, 4> LABEL_PROPS = {{
            {"text", STRING, "", {}, BOUND, "The text."},
            {"role", TYPE_ROLE, "body", {}, FIXED, "Its type role."},
            {"colour", COLOUR_TOKEN, "text", {}, BOUND, "Its colour."},
            {"align", ENUM, "left", TEXT_ALIGNS, FIXED, "Its alignment in its bounds."},
        }};

        constexpr std::array<prop_desc, 1> SEPARATOR_PROPS = {{
            {"direction", ENUM, "vertical", SEPARATOR_DIRECTIONS, FIXED, "A 1 x 20 line between controls, or a rule."},
        }};

        constexpr std::array<prop_desc, 10> DROPDOWN_PROPS = {{
            {"label", STRING, "", {}, BOUND, "The label (button look)."},
            {"value", STRING, "", {}, BOUND, "The current value: the muted detail, or the field's text."},
            {"look", ENUM, "button", DROPDOWN_LOOKS, FIXED, "A value button, or a field in a property row."},
            {"height", ENUM, "regular", CONTROL_HEIGHTS, FIXED, "The height (a field in a property row is tiny)."},
            {"open", BOOL, "false", {}, BOUND, "Its menu is up: an open dropdown's look."},
            {"fill", BOOL, "false", {}, FIXED, "Takes the width left on the line (a field always does)."},
            {"marks", FLAGS, "none", FIELD_MARK_BITS, BOUND, "A field's marks (field look only)."},
            {"placeholder", BOOL, "false", {}, BOUND, "The value is a hint, in faint (field look only)."},
            {"icon", ICON, "", {}, BOUND, "The value's leading icon (field look only); none when empty."},
            {"destructive", BOOL, "false", {}, BOUND, "The chosen value removes data, in red (field look only)."},
        }};

        constexpr std::array<prop_desc, 3> PROGRESS_PROPS = {{
            {"fraction", NUMBER, "none", {}, BOUND_NULLABLE, "Done, 0 to 1; none: indeterminate, a segment sweeps."},
            {"label", STRING, "", {}, BOUND, "Muted text after the track (\"42 %\"); none when empty."},
            {"width", NUMBER, "0", {}, FIXED, "Its width in pixels; 0 takes the width left on the line."},
        }};

        constexpr std::array<prop_desc, 9> SPARKLINE_PROPS = {{
            {"values", LIST, "[]", {}, BOUND, "The samples, oldest first."},
            {"minimum", NUMBER, "0", {}, BOUND, "The value at the bottom."},
            {"maximum", NUMBER, "0", {}, BOUND, "The value at the top; at or below minimum, the values' own range."},
            {"label", STRING, "", {}, BOUND, "Names the line at the box's top left."},
            {"unit", STRING, "", {}, FIXED, "After the value in the tooltip (\"ms\")."},
            {"decimals", INTEGER, "2", {}, FIXED, "The tooltip's digits after the point (0 to 6)."},
            {"colour", COLOUR_TOKEN, "accent", {}, FIXED, "The line's colour."},
            {"width", NUMBER, "0", {}, FIXED, "Its width in pixels; 0 takes the width left on the line."},
            {"height", NUMBER, "0", {}, FIXED, "Its height in pixels; 0 takes the sparkline height."},
        }};

        /*===================================================================*/
        // Fields (fields.h)

        constexpr std::array<prop_desc, 12> TEXT_FIELD_PROPS = {{
            {"placeholder", STRING, "", {}, BOUND, "Shown in faint while the text is empty."},
            {"role", TYPE_ROLE, "body", {}, FIXED, "The text's role (mono for values and paths, title for a name)."},
            {"placeholderRole", TYPE_ROLE, "none", {}, FIXED_NULLABLE, "The placeholder's role; none: the text's."},
            {"height", ENUM, "small", FIELD_HEIGHTS, FIXED, "22 or 26 px at 100 %."},
            {"marks", FLAGS, "none", FIELD_MARK_BITS, BOUND, "Persisted, invalid, read only or mixed."},
            {"width", NUMBER, "0", {}, FIXED, "Its width in pixels; 0 takes the width left on the line."},
            {"corners", FLAGS, ALL_CORNERS, CORNER_BITS, FIXED, "The rounded corners."},
            {"takeFocus", BOOL, "false", {}, FIXED, "Starts the edit in this frame."},
            {"live", BOOL, "false", {}, FIXED, "The value follows the edit as it is typed (a filter)."},
            {"unbounded", BOOL, "false", {}, FIXED, "A text of any length; otherwise the edit holds 1 KiB."},
            {"suffix", STRING, "", {}, BOUND, "After the text at rest, in faint; no part of the text."},
            {"value", STRING, "", {}, EDITED, "The text, written back as the edit commits (or as it is typed, live)."},
        }};

        constexpr std::array<prop_desc, 8> SEARCH_FIELD_PROPS = {{
            {"placeholder", STRING, "", {}, BOUND, "Shown in faint while the text is empty (\"Search entities\")."},
            {"icon", ICON, "search", {}, FIXED, "The leading icon."},
            {"height", ENUM, "regular", FIELD_HEIGHTS, FIXED, "26 or 22 px at 100 %."},
            {"marks", FLAGS, "none", FIELD_MARK_BITS, BOUND, "The field marks."},
            {"width", NUMBER, "0", {}, FIXED, "Its width in pixels; 0 takes the width left on the line."},
            {"takeFocus", BOOL, "false", {}, FIXED, "Starts the edit in this frame."},
            {"live", BOOL, "false", {}, FIXED, "The value follows the edit as it is typed."},
            {"value", STRING, "", {}, EDITED, "The search text."},
        }};

        constexpr std::array<prop_desc, 15> NUMBER_FIELD_PROPS = {{
            {"speed", NUMBER, "0.01", {}, FIXED, "The value's change per pixel dragged."},
            {"minimum", NUMBER, "-inf", {}, BOUND, "The smallest value a drag or an edit leaves."},
            {"maximum", NUMBER, "inf", {}, BOUND, "The largest value a drag or an edit leaves."},
            {"decimals", INTEGER, "-1", {}, FIXED, "The digits shown; -1: the shortest text that reads back exactly."},
            {"height", ENUM, "small", FIELD_HEIGHTS, FIXED, "22 or 26 px at 100 %."},
            {"marks", FLAGS, "none", FIELD_MARK_BITS, BOUND, "The field marks."},
            {"width", NUMBER, "0", {}, FIXED, "Its width in pixels; 0 takes the width left on the line."},
            {"corners", FLAGS, ALL_CORNERS, CORNER_BITS, FIXED, "The rounded corners."},
            {"joinedLeft", BOOL, "false", {}, FIXED, "Leaves its left edge to the control it joins."},
            {"unit", STRING, "", {}, FIXED, "Muted after the value, a space apart (\"m/s\"; a \"°\" joins it)."},
            {"rounded", BOOL, "false", {}, FIXED, "At rest a float shows to three decimals, or as many as fit."},
            {"dragDecimals", INTEGER, "-1", {}, FIXED, "The fewest decimals a drag keeps; -1: those shown."},
            {"track", BOOL, "false", {}, FIXED, "A slider beside the value, where both limits are finite."},
            {"takeFocus", BOOL, "false", {}, FIXED, "Starts the number's text edit in this frame."},
            {"value", NUMBER, "", {}, EDITED, "The number (f64, f32, i64, i32 or u64)."},
        }};

        constexpr std::array<prop_desc, 8> VECTOR_FIELD_PROPS = {{
            {"number", RECORD, "{}", {}, FIXED, "Every component's number field props."},
            {"marks", FLAGS, "none", FIELD_MARK_BITS, BOUND, "Every component's marks."},
            {"width", NUMBER, "0", {}, FIXED, "Its width in pixels; 0 takes the width left on the line."},
            {"tags", ENUM, "axes", VECTOR_TAGS, FIXED, "The components' tags: X Y Z W, R G B A, none, or X Y W H."},
            {"mixed", INTEGER, "0", {}, BOUND, "Bit k set: component k shows a mixed value."},
            {"persisted", INTEGER, "0", {}, BOUND, "Bit k set: component k shows the persisted mark."},
            {"editedAxes", RECORD, "none", {}, FIXED_NULLABLE, "Out: bit k set as component k changes or commits."},
            {"values", LIST, "", {}, EDITED, "The components (two to four)."},
        }};

        constexpr std::array<prop_desc, 11> ANGLE_FIELD_PROPS = {{
            {"speed", NUMBER, "0.5", {}, FIXED, "Degrees per pixel dragged."},
            {"minimum", NUMBER, "-inf", {}, BOUND, "The smallest angle."},
            {"maximum", NUMBER, "inf", {}, BOUND, "The largest angle."},
            {"decimals", INTEGER, "-1", {}, FIXED, "The digits shown; -1: the shortest exact text."},
            {"height", ENUM, "small", FIELD_HEIGHTS, FIXED, "22 or 26 px at 100 %."},
            {"marks", FLAGS, "none", FIELD_MARK_BITS, BOUND, "The field marks."},
            {"mixed", INTEGER, "0", {}, BOUND, "Bit k set: component k shows a mixed value."},
            {"width", NUMBER, "0", {}, FIXED, "Its width in pixels; 0 takes the width left on the line."},
            {"rounded", BOOL, "false", {}, FIXED, "At rest an angle shows to three decimals, or as many as fit."},
            {"editedAxes", RECORD, "none", {}, FIXED_NULLABLE, "Out: bit k set as component k changes or commits."},
            {"degrees", LIST, "", {}, EDITED, "The angles in degrees (a rotation's Euler angles)."},
        }};

        constexpr std::array<prop_desc, 7> ENUM_FIELD_PROPS = {{
            {"names", LIST, "[]", {}, BOUND, "The choices' names, in order."},
            {"enabled", LIST, "[]", {}, BOUND, "Whether each name can be chosen; a name past its end can."},
            {"placeholder", STRING, "", {}, BOUND, "Shown in faint while nothing is selected."},
            {"height", ENUM, "small", FIELD_HEIGHTS, FIXED, "22 or 26 px at 100 %."},
            {"marks", FLAGS, "none", FIELD_MARK_BITS, BOUND, "The field marks."},
            {"width", NUMBER, "0", {}, FIXED, "Its width in pixels; 0 takes the width left on the line."},
            {"selected", INTEGER, "", {}, EDITED, "The chosen name's index; one past the end: none."},
        }};

        constexpr std::array<prop_desc, 8> REFERENCE_FIELD_PROPS = {{
            {"icon", ICON, "", {}, BOUND, "The referenced thing's icon; none when empty."},
            {"display", STRING, "", {}, BOUND, "What the field shows at rest (a name for a guid)."},
            {"placeholder", STRING, "", {}, BOUND, "Shown in faint while the value is empty."},
            {"role", TYPE_ROLE, "body", {}, FIXED, "The value's role when it shows itself (mono: guids)."},
            {"height", ENUM, "small", FIELD_HEIGHTS, FIXED, "22 or 26 px at 100 %."},
            {"marks", FLAGS, "none", FIELD_MARK_BITS, BOUND, "The field marks."},
            {"width", NUMBER, "0", {}, FIXED, "Its width in pixels; 0 takes the width left on the line."},
            {"value", STRING, "", {}, EDITED, "The reference (a guid or an asset path)."},
        }};

        constexpr std::array<prop_desc, 5> COLOUR_SWATCH_PROPS = {{
            {"marks", FLAGS, "none", FIELD_MARK_BITS, BOUND, "The field marks."},
            {"width", NUMBER, "0", {}, FIXED, "Its width in pixels; 0 takes the width left on the line."},
            {"alpha", BOOL, "true", {}, FIXED, "Its picker edits the alpha."},
            {"hdr", BOOL, "false", {}, FIXED, "Float channels may lie past 1 and below 0, edited unclamped."},
            {"value", COLOUR, "", {}, EDITED, "The colour (a theme colour or channels)."},
        }};

        constexpr std::array<prop_desc, 8> COLOUR_FIELD_PROPS = {{
            {"marks", FLAGS, "none", FIELD_MARK_BITS, BOUND, "The numbers' and the swatch's marks."},
            {"width", NUMBER, "0", {}, FIXED, "Its width in pixels; 0 takes the width left on the line."},
            {"alpha", BOOL, "true", {}, FIXED, "Shows and edits the alpha of four channels."},
            {"hdr", BOOL, "false", {}, FIXED, "The channels may lie past 1 and below 0."},
            {"mixed", INTEGER, "0", {}, BOUND, "Bit k set: number k of the form shown shows a mixed value."},
            {"editedAxes", RECORD, "none", {}, FIXED_NULLABLE, "Out: bit k set as component k changes or commits."},
            {"editedHsv", RECORD, "none", {}, FIXED_NULLABLE, "Out: the hue and saturation an edit of a grey keeps."},
            {"channels", LIST, "", {}, EDITED, "The channels (three or four)."},
        }};

        constexpr std::array<prop_desc, 11> ASSET_SLOT_PROPS = {{
            {"thumbnail", COLOUR, "none", {}, BOUND_NULLABLE, "The thumbnail's colour; none: the icon shows."},
            {"icon", ICON, "", {}, BOUND, "The kind of the asset, or of what an empty slot takes."},
            {"display", STRING, "", {}, BOUND, "What the name field shows at rest (the asset's name for a guid)."},
            {"placeholder", STRING, "", {}, BOUND, "Shown in faint while the path is empty."},
            {"marks", FLAGS, "none", FIELD_MARK_BITS, BOUND, "The field marks."},
            {"width", NUMBER, "0", {}, FIXED, "Its width in pixels; 0 takes the width left on the line."},
            {"missing", BOOL, "false", {}, BOUND, "The asset is gone: a problem icon, the name in warning."},
            {"takesDrop", BOOL, "false", {}, BOUND, "What is being dragged now may land here."},
            {"refusal", STRING, "", {}, BOUND, "Why it may not, a short line under the dragged name."},
            {"actions", RECORD, "none", {}, FIXED_NULLABLE, "The picker, preview, reveal, and clear controls."},
            {"value", STRING, "", {}, EDITED, "The asset's path."},
        }};

        constexpr std::array<prop_desc, 12> PATH_FIELD_PROPS = {{
            {"kind", ENUM, "open_file", PATH_KINDS, FIXED, "What the system's dialog picks: a file or a folder."},
            {"filterName", STRING, "", {}, FIXED, "The dialog's file type, for a file."},
            {"extensions", STRING, "", {}, FIXED, "Its extensions without dots, a space apart; empty: any file."},
            {"folder", STRING, "", {}, BOUND, "Where the dialog opens; empty: a folder field's path, or the system's."},
            {"placeholder", STRING, "", {}, BOUND, "Shown in faint while the path is empty."},
            {"height", ENUM, "small", FIELD_HEIGHTS, FIXED, "22 or 26 px at 100 %."},
            {"marks", FLAGS, "none", FIELD_MARK_BITS, BOUND, "The field marks."},
            {"width", NUMBER, "0", {}, FIXED, "Its width in pixels; 0 takes the width left on the line."},
            {"takeFocus", BOOL, "false", {}, FIXED, "Starts the text's edit in this frame."},
            {"live", BOOL, "false", {}, FIXED, "The value follows the edit as it is typed."},
            {"suffix", STRING, "", {}, BOUND, "After the path at rest, in faint; no part of the path."},
            {"value", STRING, "", {}, EDITED, "The path, typed or chosen."},
        }};

        /*===================================================================*/
        // The colour picker and gradient stops (colour_picker.h)

        constexpr std::array<prop_desc, 4> COLOUR_PICKER_PROPS = {{
            {"alpha", BOOL, "true", {}, FIXED, "The alpha strip and channel."},
            {"hdr", BOOL, "false", {}, FIXED, "Float channels may lie past 1 and below 0 (an HDR colour)."},
            {"before", COLOUR, "none", {}, BOUND_NULLABLE, "The colour before the edit, shown beside the colour now."},
            {"value", COLOUR, "", {}, EDITED, "The colour (a theme colour or channels)."},
        }};

        constexpr std::array<prop_desc, 6> GRADIENT_STOPS_PROPS = {{
            {"minStops", INTEGER, "2", {}, FIXED, "The fewest stops: the remove button is disabled at it."},
            {"maxStops", INTEGER, "4", {}, FIXED, "The most stops: a press on the bar adds none at it."},
            {"alpha", BOOL, "true", {}, FIXED, "The stops' colours may be translucent."},
            {"width", NUMBER, "0", {}, FIXED, "Its width in pixels; 0 takes the width left on the line."},
            {"marks", FLAGS, "none", FIELD_MARK_BITS, BOUND, "The field marks (invalid: the bar's edge in error)."},
            {"stops", LIST, "", {}, EDITED, "The stops, each a colour and a position."},
        }};

        /*===================================================================*/
        // Popups (popups.h)

        constexpr std::array<prop_desc, 4> MENU_PROPS = {{
            {"label", STRING, "", {}, BOUND, "The title in a menu bar, or the submenu's row."},
            {"icon", ICON, "", {}, FIXED, "A submenu row's leading icon."},
            {"enabled", BOOL, "true", {}, BOUND, "False: drawn disabled and never opens."},
            {"split", BOOL, "false", {}, FIXED, "A submenu whose name is a choice of its own; the arrow opens it."},
        }};

        constexpr std::array<prop_desc, 10> MENU_ITEM_PROPS = {{
            {"label", STRING, "", {}, BOUND, "The item's label."},
            {"shortcut", STRING, "", {}, FIXED, "A shortcut hint (\"Ctrl+S\"); the caller binds the key."},
            {"detail", STRING, "", {}, BOUND, "What tells the row apart (a recent project's folder)."},
            {"icon", ICON, "", {}, FIXED, "A leading icon; none when empty."},
            {"emphasis", TONE, "none", {}, FIXED, "Error: a destructive action's row."},
            {"checked", BOOL, "false", {}, BOUND, "A tick in the mark column."},
            {"enabled", BOOL, "true", {}, BOUND, "False: drawn disabled and never pressed."},
            {"expanded", BOOL, "none", {}, prop_flags::BINDABLE | prop_flags::NULLABLE,
              "A group's heading with a chevron, open or closed; none: an ordinary item."},
            {"nested", BOOL, "false", {}, FIXED, "Indented under an open group's heading."},
            {"suggested", BOOL, "false", {}, BOUND, "The match that Enter takes from a search field."},
        }};

        constexpr std::array<prop_desc, 4> POPUP_MENU_PROPS = {{
            {"anchor", RECT, "none", {}, FIXED_NULLABLE, "The opener's rectangle; none: the item submitted last."},
            {"openerWidth", BOOL, "true", {}, FIXED, "At least as wide as the anchor (a dropdown's menu)."},
            {"alignRight", BOOL, "false", {}, FIXED, "Its right edge on the opener's, where it fits."},
            {"keepSide", BOOL, "false", {}, FIXED, "Scrolls on the side it opened as groups open and close."},
        }};

        constexpr std::array<prop_desc, 2> CONTEXT_MENU_PROPS = {{
            {"target", ENUM, "item", CONTEXT_TARGETS, FIXED, "Opens over the last item, the window, or by its key."},
            {"overItems", BOOL, "false", {}, FIXED, "A window's menu opens over its items as well."},
        }};

        constexpr std::array<prop_desc, 7> LIST_ROW_PROPS = {{
            {"text", STRING, "", {}, BOUND, "The row's text."},
            {"detail", STRING, "", {}, BOUND, "Text after it (a pin's value)."},
            {"icon", ICON, "", {}, BOUND, "A leading icon; none when empty."},
            {"detailRole", TYPE_ROLE, "mono", {}, FIXED, "The detail's role."},
            {"detailColour", COLOUR_TOKEN, "muted", {}, FIXED, "The detail's colour."},
            {"enabled", BOOL, "true", {}, BOUND, "False: drawn disabled and never chosen."},
            {"emphasis", TONE, "none", {}, FIXED, "Error: a choice that removes something."},
        }};

        constexpr std::array<item_desc, 1> POPUP_LIST_ITEMS = {{
            {"list_row", LIST_ROW_PROPS, "One row: an icon, a text and a detail."},
        }};

        constexpr std::array<prop_desc, 8> POPUP_LIST_PROPS = {{
            {"anchor", RECT, "none", {}, FIXED_NULLABLE, "The opener's rectangle; none: the item submitted last."},
            {"empty", STRING, "", {}, BOUND, "The one line shown without rows."},
            {"maxWidth", NUMBER, "480", {}, FIXED, "The widest it grows, at 100 %."},
            {"visibleRows", INTEGER, "12", {}, FIXED, "The rows shown before it scrolls."},
            {"selected", INTEGER, "none", {}, BOUND_NULLABLE, "The current value's row, drawn selected and focused."},
            {"search", RECORD, "none", {}, FIXED_NULLABLE, "The live search above the rows; none: a list without one."},
            {"keepFirst", BOOL, "false", {}, FIXED, "The search always shows the first row (a picker's None)."},
            {"rows", LIST, "", {}, GIVEN, "The rows (list_row)."},
        }};

        constexpr std::array<event_desc, 1> POPUP_LIST_EVENTS = {{
            {"chosen", "The index of the row clicked or entered; the list closes."},
        }};

        constexpr std::array<prop_desc, 4> DIALOG_PROPS = {{
            {"title", STRING, "", {}, BOUND, "The title row."},
            {"minWidth", NUMBER, "360", {}, FIXED, "The narrowest it is, at 100 %."},
            {"note", STRING, "", {}, BOUND, "One muted line between the content and the buttons."},
            {"prompt", BOOL, "false", {}, FIXED, "A prompt at least 420 px wide, its title in the body, not in a bar."},
        }};

        constexpr std::array<event_desc, 1> DIALOG_EVENTS = {{
            {"choice", "The button pressed (confirm, alternative or cancel); Enter confirms and Escape cancels."},
        }};

        constexpr std::array<prop_desc, 1> TOOLTIP_PROPS = {{
            {"text", STRING, "", {}, GIVEN, "The tooltip's text, shown while the pointer rests on the item before it."},
        }};

        constexpr std::array<prop_desc, 1> SHOW_TOOLTIP_PROPS = {{
            {"text", STRING, "", {}, GIVEN, "The tooltip's text, shown at the pointer in this frame."},
        }};

        /*===================================================================*/
        // Views (views.h)

        constexpr std::array<prop_desc, 24> TREE_ROW_PROPS = {{
            {"name", STRING, "", {}, BOUND, "The row's name."},
            {"icon", ICON, "", {}, BOUND, "A type icon; none when empty."},
            {"badge", STRING, "", {}, BOUND, "Trailing text in the badge's tone."},
            {"badgeIcon", ICON, "", {}, BOUND, "The badge's leading icon."},
            {"count", STRING, "", {}, BOUND, "Trailing muted text (a child count)."},
            {"hint", STRING, "", {}, BOUND, "A tooltip over the trailing parts."},
            {"key", INTEGER, "0", {}, BOUND, "A keyed tree's identity of the row."},
            {"badgeTone", TONE, "persist", {}, FIXED, "The badge's tone."},
            {"parent", INTEGER, "none", {}, BOUND_NULLABLE, "The parent row's index; none: a top row."},
            {"drops", FLAGS, "before|after|inside", TREE_DROP_BITS, BOUND, "Where a dragged row may go."},
            {"depth", INTEGER, "0", {}, BOUND, "The indent level."},
            {"hasChildren", BOOL, "false", {}, BOUND, "Shows the chevron."},
            {"expanded", BOOL, "false", {}, TWO_WAY, "The chevron points down; a toggle event turns it."},
            {"selected", BOOL, "false", {}, TWO_WAY, "The selected look; a select event changes it."},
            {"heading", BOOL, "false", {}, FIXED, "The root row: heading in strong."},
            {"dimmed", BOOL, "false", {}, BOUND, "A disabled entity: its name and icon dimmed."},
            {"changed", BOOL, "false", {}, BOUND, "The change dot."},
            {"pinned", BOOL, "false", {}, BOUND, "The filled pin in persist, in its own column."},
            {"markers", BOOL, "false", {}, FIXED, "Keeps the pin's and the dot's columns when they are empty."},
            {"draggable", BOOL, "true", {}, FIXED, "False: never picked up."},
            {"iconSpace", BOOL, "false", {}, FIXED, "Without an icon, keeps its column."},
            {"nameDotKey", STRING, "", {}, FIXED, "The key of a status dot after the name; none when empty."},
            {"payload", STRING, "", {}, BOUND, "What a drag of the row carries to other views; none when empty."},
            {"openHint", STRING, "", {}, BOUND, "Shows an arrow that opens the row; its tooltip."},
        }};

        constexpr std::array<item_desc, 1> TREE_VIEW_ITEMS = {{
            {"tree_row", TREE_ROW_PROPS, "One row, in pre-order."},
        }};

        constexpr std::array<prop_desc, 6> TREE_VIEW_PROPS = {{
            {"rows", INTEGER, "0", {}, BOUND, "How many rows it lists; only the visible ones are drawn."},
            {"size", VECTOR, "(0, 0)", {}, FIXED, "Its size; 0 takes what is left of the region."},
            {"multiSelect", BOOL, "false", {}, FIXED, "Ctrl and Shift toggle and extend the selection."},
            {"dragDrop", BOOL, "false", {}, FIXED, "Rows are dragged and dropped on the view (reparenting)."},
            {"keyed", BOOL, "false", {}, FIXED, "Each row's key is its identity."},
            {"firstKeyRow", INTEGER, "0", {}, FIXED, "The first row the keyboard moves to."},
        }};

        constexpr std::array<event_desc, 7> TREE_VIEW_EVENTS = {{
            {"select", "A row clicked or moved to by a key, with the mode (replace, toggle, range, clear)."},
            {"toggle", "A row's chevron or Left and Right: expand or collapse it."},
            {"activate", "A double click or Enter on a row."},
            {"open", "A row's arrow at the right clicked, or Ctrl+Enter on the row."},
            {"context", "The right button released on a row (or below the rows), with where."},
            {"drop", "A dragged row dropped before, after or inside another."},
            {"rename", "The rename field's edit (started, changed, committed, cancelled)."},
        }};

        constexpr std::array<prop_desc, 15> GRID_TILE_PROPS = {{
            {"caption", STRING, "", {}, BOUND, "The caption under the thumbnail, cut to one line."},
            {"note", STRING, "", {}, BOUND, "The line under the caption in a grid with notes."},
            {"icon", ICON, "", {}, BOUND, "The type icon shown without a thumbnail."},
            {"hint", STRING, "", {}, BOUND, "A tooltip while the pointer rests on the tile."},
            {"payload", STRING, "", {}, BOUND, "What a drag of the tile carries; empty: it is not dragged."},
            {"thumbnail", INTEGER, "0", {}, BOUND, "A renderer texture; 0: the icon shows."},
            {"uvMin", VECTOR, "(0, 0)", {}, FIXED, "The thumbnail's top left texture coordinate."},
            {"uvMax", VECTOR, "(1, 1)", {}, FIXED, "The thumbnail's bottom right texture coordinate."},
            {"key", INTEGER, "0", {}, BOUND, "A keyed grid's identity of the tile."},
            {"band", COLOUR_TOKEN, "clear", {}, BOUND, "A banded grid's band under the square; clear: none."},
            {"mark", ICON, "", {}, BOUND, "An icon in the square's top right corner."},
            {"markColour", COLOUR_TOKEN, "warning", {}, FIXED, "The mark's colour."},
            {"selected", BOOL, "false", {}, TWO_WAY, "The selected look."},
            {"dimmed", BOOL, "false", {}, BOUND, "Drawn dimmed."},
            {"editing", BOOL, "false", {}, BOUND, "Leaves out the caption, for a field drawn in its place."},
        }};

        constexpr std::array<item_desc, 1> GRID_VIEW_ITEMS = {{
            {"grid_tile", GRID_TILE_PROPS, "One tile: a thumbnail or an icon over a caption."},
        }};

        constexpr std::array<prop_desc, 8> GRID_VIEW_PROPS = {{
            {"tiles", INTEGER, "0", {}, BOUND, "How many tiles it lists; only the visible rows are drawn."},
            {"size", VECTOR, "(0, 0)", {}, FIXED, "Its size; 0 takes what is left of the region."},
            {"multiSelect", BOOL, "false", {}, FIXED, "Ctrl and Shift toggle and extend the selection."},
            {"dragSource", BOOL, "false", {}, FIXED, "A tile with a payload is dragged out of the view."},
            {"keyed", BOOL, "false", {}, FIXED, "Each tile's key is its identity."},
            {"bands", BOOL, "false", {}, FIXED, "Tiles of assets: a colour band under each, filled icons."},
            {"notes", BOOL, "false", {}, FIXED, "A second line under each caption."},
            {"toTop", BOOL, "false", {}, FIXED, "The tiles go back to their top: they are other tiles."},
        }};

        constexpr std::array<event_desc, 4> GRID_VIEW_EVENTS = {{
            {"select", "A tile clicked or moved to by a key."},
            {"activate", "A double click or Enter on a tile."},
            {"context", "The right button released on a tile, with where."},
            {"dragStarted", "The tile whose drag began."},
        }};

        constexpr std::array<prop_desc, 12> LOG_LINE_PROPS = {{
            {"time", STRING, "", {}, BOUND, "The time it was logged at (\"12:02:41.118\")."},
            {"category", STRING, "", {}, BOUND, "Its category."},
            {"message", STRING, "", {}, BOUND, "Its message, cut with an ellipsis."},
            {"level", ENUM, "info", LOG_LEVELS, BOUND, "Its level, which colours the line."},
            {"pressable", BOOL, "false", {}, FIXED, "It shows that it is under the pointer, and tells of a click."},
            {"sequence", INTEGER, "0", {}, BOUND, "What keeps a line's identity as lines move; 0: its row."},
            {"occurrences", INTEGER, "0", {}, BOUND, "Above one, a chevron and how often it was logged."},
            {"expanded", BOOL, "false", {}, TWO_WAY, "Its single times are listed under it."},
            {"occurrence", BOOL, "false", {}, FIXED, "One of those times: a time and an indented text."},
            {"diagnostic", STRING, "", {}, BOUND, "A script error's full text; the category is then its place."},
            {"selected", BOOL, "false", {}, BOUND, "It stays marked: the error Open Script opens."},
            {"note", STRING, "", {}, BOUND, "A short remark at the line's end; the message gives way to it."},
        }};

        constexpr std::array<prop_desc, 4> HISTORY_ENTRY_PROPS = {{
            {"label", STRING, "", {}, BOUND, "What the entry did."},
            {"detail", STRING, "", {}, BOUND, "Muted text after it."},
            {"undone", BOOL, "false", {}, BOUND, "Undone: drawn dimmed."},
            {"current", BOOL, "false", {}, BOUND, "The entry the stack is at."},
        }};

        constexpr std::array<item_desc, 2> LIST_VIEW_ITEMS = {{
            {"log_line", LOG_LINE_PROPS, "A log line (the log look)."},
            {"history_entry", HISTORY_ENTRY_PROPS, "A history entry (the history look)."},
        }};

        constexpr std::array<prop_desc, 8> LIST_VIEW_PROPS = {{
            {"rows", INTEGER, "0", {}, BOUND, "How many rows it lists; only the visible ones are drawn."},
            {"look", ENUM, "log", LIST_LOOKS, FIXED, "Log lines or history entries."},
            {"size", VECTOR, "(0, 0)", {}, FIXED, "Its size; 0 takes what is left of the region."},
            {"follow", BOOL, "false", {}, BOUND, "Auto-scroll: at its bottom, it stays there as rows are added."},
            {"showTime", BOOL, "true", {}, FIXED, "The log look's time column."},
            {"resizable", BOOL, "false", {}, FIXED, "Log look: drag a column's ruled edge; double-click resets."},
            {"persistScope", STRING, "", {}, FIXED, "Keeps dragged widths per user under this scope; empty: none."},
            {"rowShift", INTEGER, "none", {}, BOUND_NULLABLE,
              "The change in the visible row's index. Zero holds the view. Omit to allow automatic scrolling."},
        }};

        constexpr std::array<event_desc, 1> LIST_VIEW_EVENTS = {{
            {"entryPressed", "A history entry clicked (history look)."},
        }};

        constexpr std::array<prop_desc, 6> TABLE_COLUMN_PROPS = {{
            {"header", STRING, "", {}, BOUND, "The header cell's text."},
            {"track", RECORD, "{}", {}, FIXED, "The column's width: fixed, fit or fill (a slot)."},
            {"align", ENUM, "left", TEXT_ALIGNS, FIXED, "The cells' alignment."},
            {"sortable", BOOL, "false", {}, FIXED, "A click on the header sorts by the column."},
            {"resizable", BOOL, "false", {}, FIXED, "The header's ruled edge drags the width."},
            {"least", NUMBER, "0", {}, FIXED, "How narrow it gets where the table is too narrow; 0: it stays."},
        }};

        constexpr std::array<item_desc, 1> TABLE_VIEW_ITEMS = {{
            {"table_column", TABLE_COLUMN_PROPS, "One column: a header and a width; rows are table_row widgets."},
        }};

        constexpr std::array<prop_desc, 9> TABLE_VIEW_PROPS = {{
            {"columns", LIST, "[]", {}, BOUND, "The columns (table_column)."},
            {"rows", INTEGER, "0", {}, BOUND, "How many rows it lists; only the visible ones are drawn."},
            {"sort", RECORD, "{}", {}, TWO_WAY, "The column it is sorted by and the direction."},
            {"size", VECTOR, "(0, 0)", {}, FIXED, "Its size; 0 takes what is left of the region."},
            {"selectable", BOOL, "false", {}, FIXED, "Rows hover and press."},
            {"dragSource", BOOL, "false", {}, FIXED, "A selectable row with a payload is dragged out of the view."},
            {"keyed", BOOL, "false", {}, FIXED, "Each row's key is its identity."},
            {"persistScope", STRING, "", {}, FIXED, "Keeps dragged widths per user under this scope; empty: none."},
            {"toTop", BOOL, "false", {}, BOUND, "The rows are other ones than before: back to their top."},
        }};

        constexpr std::array<prop_desc, 4> SPLIT_VIEW_PROPS = {{
            {"width", NUMBER, "190", {}, FIXED, "The first pane's width at 100 % until its divider is dragged."},
            {"least", NUMBER, "100", {}, FIXED, "The least the first pane keeps, at 100 %."},
            {"leastSecond", NUMBER, "200", {}, FIXED, "The least the second pane keeps, at 100 %."},
            {"persistScope", STRING, "", {}, FIXED, "Keeps the dragged width per user under this scope; empty: none."},
        }};

        constexpr std::array<event_desc, 1> SPLIT_VIEW_EVENTS = {{
            {"resized", "The divider dragged."},
        }};

        constexpr std::array<event_desc, 2> TABLE_VIEW_EVENTS = {{
            {"sorted", "A sortable header clicked: the new column and direction."},
            {"resized", "A column's edge dragged."},
        }};

        constexpr std::array<prop_desc, 5> TABLE_ROW_PROPS = {{
            {"selected", BOOL, "false", {}, TWO_WAY, "The selected look."},
            {"payload", STRING, "", {}, BOUND, "What a drag of the row carries."},
            {"dragLabel", STRING, "", {}, BOUND, "Shown at the pointer while the row is carried."},
            {"key", INTEGER, "0", {}, BOUND, "A keyed table's identity of the row."},
            {"allowOverlap", BOOL, "true", {}, FIXED, "Widgets in its cells take the pointer over the row."},
        }};

        constexpr std::array<event_desc, 4> TABLE_ROW_EVENTS = {{
            {"pressed", "A click on the row (a selectable table)."},
            {"reached", "The keyboard moved onto the row."},
            {"activated", "A double click or Enter on the row."},
            {"contextMenu", "The right button released on the row."},
        }};

        constexpr std::array<prop_desc, 4> EMPTY_STATE_PROPS = {{
            {"icon", ICON, "", {}, FIXED, "An icon over the line."},
            {"text", STRING, "", {}, BOUND, "The line, wrapped and centred."},
            {"action", STRING, "", {}, BOUND, "A button under the line (\"Clear filter\"); none when empty."},
            {"colour", COLOUR_TOKEN, "muted", {}, FIXED, "The line's colour."},
        }};

        /*===================================================================*/
        // Containers (containers.h)

        constexpr std::array<prop_desc, 3> VIEWPORT_BAR_PROPS = {{
            {"edge", ENUM, "", BAR_EDGES, CHOSEN, "The viewport edge it docks to."},
            {"height", NUMBER, "", {}, CHOSEN, "Its height in pixels."},
            {"navigable", BOOL, "true", {}, OPTIONAL_ARGUMENT, "The keyboard reaches its controls."},
        }};

        constexpr std::array<prop_desc, 1> PANEL_SHELL_PROPS = {{
            {"chrome", RECORD, "", {}, CHOSEN, "The panel's chrome: its window, header actions and strips."},
        }};

        constexpr std::array<prop_desc, 2> SCREEN_PROPS = {{
            {"columnWidth", NUMBER, "0", {}, FIXED, "A centred column's width; 0: the whole viewport."},
            {"margin", NUMBER, "24", {}, FIXED, "The space around the column."},
        }};

        constexpr std::array<prop_desc, 1> TOOLBAR_STRIP_PROPS = {{
            {"size", ENUM, "main", STRIP_SIZES, OPTIONAL_ARGUMENT, "The main toolbar, a sub strip or a tool row."},
        }};

        constexpr std::array<prop_desc, 1> TOOLBAR_GROUP_PROPS = {{
            {"look", ENUM, "segmented", GROUP_LOOKS, OPTIONAL_ARGUMENT, "A sunken track around its controls, or none."},
        }};

        constexpr std::array<prop_desc, 6> STATUS_SEGMENT_PROPS = {{
            {"text", STRING, "", {}, BOUND, "The segment's text."},
            {"icon", ICON, "", {}, BOUND, "A leading icon; none when empty."},
            {"colour", COLOUR_TOKEN, "statusText", {}, FIXED, "The text's colour (statusDim for secondary text)."},
            {"role", TYPE_ROLE, "caption", {}, FIXED, "The text's role (mono_small for numbers)."},
            {"dot", BOOL, "false", {}, BOUND, "A leading online dot."},
            {"trailing", BOOL, "false", {}, FIXED, "Goes after the spacer, at the right."},
        }};

        constexpr std::array<item_desc, 1> STATUS_STRIP_ITEMS = {{
            {"status_segment", STATUS_SEGMENT_PROPS, "One segment, leading or trailing."},
        }};

        constexpr std::array<prop_desc, 8> PROPERTY_GRID_PROPS = {{
            {"reveal", RECORD, "none", {}, FIXED_NULLABLE, "A request to scroll to a row and highlight it."},
            {"width", NUMBER, "0", {}, FIXED, "The grid's width; 0 takes the width left."},
            {"pinColumn", BOOL, "true", {}, BOUND,
              "Pins exist (play): section headers show their pin; rows reserve no pin slot."},
            {"labelWidth", NUMBER, "0", {}, FIXED, "The label slot at 100 %; 0: 78 px, the inspector's."},
            {"firstRule", BOOL, "true", {}, FIXED, "The first section's rule above its header; false under a rule."},
            {"resizable", BOOL, "false", {}, FIXED, "A rule per section in its label gap: drag, double-click resets."},
            {"persistScope", STRING, "", {}, FIXED, "Keeps dragged widths per user under this scope; empty: none."},
            {"page", BOOL, "false", {}, FIXED, "A settings window's page: plain titles, taller rows, always open."},
        }};

        constexpr std::array<prop_desc, 18> PROPERTY_SECTION_PROPS = {{
            {"title", STRING, "", {}, BOUND, "The header's title."},
            {"icon", ICON, "", {}, FIXED, "An icon before the title."},
            {"tag", STRING, "", {}, BOUND, "A mono tag at the header's end."},
            {"checked", BOOL, "none", {}, prop_flags::BINDABLE | prop_flags::TWO_WAY | prop_flags::NULLABLE,
              "The header's checkbox; none: no checkbox."},
            {"checkLabel", STRING, "", {}, FIXED, "The checkbox's accessible name; its tooltip without checkHint."},
            {"checkHint", STRING, "", {}, FIXED, "The checkbox's tooltip."},
            {"marks", RECORD, "{}", {}, BOUND, "The change dot, the pin and the label lit (row_marks)."},
            {"pinLabel", STRING, "", {}, FIXED, "The pin's accessible name and tooltip."},
            {"changeLabel", STRING, "", {}, FIXED, "The change dot's tooltip."},
            {"defaultOpen", BOOL, "true", {}, FIXED, "The open state of a section never toggled."},
            {"widthKey", STRING, "", {}, FIXED, "What keeps its label width in a resizable grid; empty: its key."},
            {"hint", STRING, "", {}, BOUND, "The header's tooltip, including over the tag."},
            {"keepTitle", BOOL, "false", {}, FIXED, "Cut the tag first to leave the title at least half the space."},
            {"problem", BOOL, "false", {}, BOUND, "A tinted header with an error sign beside the title."},
            {"partlyChecked", BOOL, "false", {}, BOUND, "Only a part of what the checkbox switches is on."},
            {"checkScope", INTEGER, "none", {}, FIXED_NULLABLE, "What the checkbox acts on; a change ends its press."},
            {"initialLabelWidth", NUMBER, "0", {}, FIXED, "Its label slot at 100 % until dragged; 0: the grid's."},
            {"checkDisabled", BOOL, "false", {}, BOUND, "Disable the checkbox alone. The section still folds."},
        }};

        constexpr std::array<event_desc, 3> SECTION_EVENTS = {{
            {"toggled", "The header clicked: the section opens or closes."},
            {"checked", "The header's checkbox pressed."},
            {"pinned", "The header's pin pressed."},
        }};

        constexpr std::array<prop_desc, 13> PROPERTY_ROW_PROPS = {{
            {"label", STRING, "", {}, BOUND, "The label slot's text."},
            {"hint", STRING, "", {}, BOUND, "The row's tooltip."},
            {"valuesHint", STRING, "", {}, BOUND, "The tooltip over the values, where it is another."},
            {"marks", RECORD, "{}", {}, BOUND,
              "The status column's pin (shown under the pointer where it can be pinned) or change dot, and the "
              "persisted mark (row_marks)."},
            {"pinLabel", STRING, "", {}, FIXED, "The pin's accessible name and tooltip."},
            {"changeLabel", STRING, "", {}, FIXED, "The change dot's tooltip."},
            {"lines", INTEGER, "1", {}, FIXED, "Value lines (a matrix's four)."},
            {"height", NUMBER, "0", {}, FIXED, "The values' height in pixels instead of lines (cards); 0: by lines."},
            {"readOnly", BOOL, "false", {}, BOUND, "The values take the read-only mark."},
            {"item", RECORD, "none", {}, FIXED_NULLABLE, "The list item's grip, focus request, and bin."},
            {"mixed", BOOL, "false", {}, BOUND, "The values take the mixed mark."},
            {"valueClicks", BOOL, "false", {}, FIXED, "Shift+right click copies the value, Shift+click pastes."},
            {"pasteScope", STRING, "", {}, FIXED, "The owner on which a Shift+click must finish."},
        }};

        constexpr std::array<event_desc, 3> ROW_EVENTS = {{
            {"pinned", "The row's pin pressed (it shows under the pointer), or the row Alt+clicked."},
            {"copied", "Shift+right click on the row: copy its value."},
            {"pasted", "Shift+click on the row: paste over its value."},
        }};

        constexpr std::array<prop_desc, 15> PROPERTY_GROUP_PROPS = {{
            {"label", STRING, "", {}, BOUND, "The group row's label."},
            {"detail", STRING, "", {}, BOUND, "A muted summary in the values (\"3 items\")."},
            {"hint", STRING, "", {}, BOUND, "The row's tooltip."},
            {"marks", RECORD, "{}", {}, BOUND, "The status column's pin or change dot of the whole (row_marks)."},
            {"pinLabel", STRING, "", {}, FIXED, "The pin's accessible name and tooltip."},
            {"changeLabel", STRING, "", {}, FIXED, "The change dot's tooltip."},
            {"defaultOpen", BOOL, "false", {}, FIXED, "The open state of a group never toggled."},
            {"valueClicks", BOOL, "false", {}, FIXED, "Shift+right click copies the value, Shift+click pastes."},
            {"pasteScope", STRING, "", {}, FIXED, "The owner on which a Shift+click must finish."},
            {"canAdd", BOOL, "false", {}, BOUND, "Offers Add at the end of the heading."},
            {"addLabel", STRING, "", {}, BOUND, "A named action in place of the standard Add button."},
            {"emptyList", BOOL, "false", {}, BOUND, "An empty list has no rows to fold."},
            {"actionScope", STRING, "", {}, FIXED, "The owner on which an Add press must finish."},
            {"category", BOOL, "false", {}, FIXED, "An open category shows change dots on its rows."},
            {"revealChild", BOOL, "false", {}, BOUND, "Opens the group to reveal a row with a separate path."},
        }};

        constexpr std::array<event_desc, 4> GROUP_EVENTS = {{
            {"toggled", "The row's chevron clicked: the group opens or closes."},
            {"pinned", "The row's pin pressed (it shows under the pointer), or the row Alt+clicked."},
            {"copied", "Shift+right click on the row: copy its value."},
            {"pasted", "Shift+click on the row: paste over its value."},
        }};

        constexpr std::array<prop_desc, 6> OVERLAY_SPAN_PROPS = {{
            {"text", STRING, "", {}, BOUND, "The span's text."},
            {"icon", ICON, "", {}, BOUND, "A leading icon; none when empty."},
            {"role", TYPE_ROLE, "mono_small", {}, FIXED, "The text's role."},
            {"colour", COLOUR_TOKEN, "text", {}, FIXED, "The text's colour."},
            {"lineBreak", BOOL, "false", {}, FIXED, "Starts a new line."},
            {"trailing", BOOL, "false", {}, FIXED, "Goes to the line's end."},
        }};

        constexpr std::array<item_desc, 1> OVERLAY_ITEMS = {{
            {"overlay_span", OVERLAY_SPAN_PROPS, "One span of text, on its line or the next."},
        }};

        constexpr std::array<prop_desc, 2> OVERLAY_CARD_PROPS = {{
            {"anchor", RECORD, "{}", {}, FIXED, "The area, the corner and the offset it sits at."},
            {"look", ENUM, "card", OVERLAY_LOOKS, FIXED, "A chip (one line) or a card."},
        }};

        constexpr std::array<prop_desc, 2> BANNER_PROPS = {{
            {"emphasis", TONE, "prefab", {}, FIXED, "The banner's tone (play: a banner in the play tone)."},
            {"anchor", RECORD, "none", {}, FIXED_NULLABLE, "Over a picture at a corner; none: in the flow."},
        }};

        constexpr std::array<prop_desc, 7> PICTURE_PROPS = {{
            {"texture", INTEGER, "0", {}, BOUND, "A renderer texture; 0: the backdrop alone."},
            {"uvMin", VECTOR, "(0, 0)", {}, FIXED, "The top left texture coordinate."},
            {"uvMax", VECTOR, "(1, 1)", {}, FIXED, "The bottom right texture coordinate."},
            {"backdrop", ENUM, "viewport", PICTURE_BACKDROPS, FIXED, "What shows behind the texture."},
            {"input", ENUM, "none", PICTURE_INPUTS, FIXED, "None, or a surface that takes the pointer."},
            {"takesPress", BOOL, "false", {}, BOUND, "A surface takes a press in the frame it is drawn first."},
            {"playBorder", BOOL, "false", {}, BOUND, "The play border inside its edge."},
        }};

        constexpr std::array<event_desc, 3> PICTURE_EVENTS = {{
            {"hovered", "The pointer is over it."},
            {"held", "A button went down on it and is still down."},
            {"pressed", "A click on it."},
        }};

        /*===================================================================*/
        // The catalogue

        constexpr std::array<widget_kind, 1> COLOUR_PICKER_PARTS = {widget_kind::COLOUR_SLIDER};
        constexpr std::array<widget_kind, 2> GRADIENT_PARTS = {widget_kind::GRADIENT_STOP, widget_kind::COLOUR_SLIDER};
        constexpr std::array<widget_kind, 1> TREE_PARTS = {widget_kind::TREE_ROW};
        constexpr std::array<widget_kind, 1> GRID_PARTS = {widget_kind::GRID_TILE};
        constexpr std::array<widget_kind, 2> LIST_PARTS = {widget_kind::LOG_ROW, widget_kind::HISTORY_ROW};
        constexpr std::array<widget_kind, 1> TABLE_PARTS = {widget_kind::TABLE_HEADER};
        constexpr std::array<widget_kind, 1> PATH_PARTS = {widget_kind::BUTTON};
        constexpr std::array<widget_kind, 1> COLOUR_FIELD_PARTS = {widget_kind::COLOUR_SWATCH};

        constexpr std::string_view CONTROLS_H = "conjure/editor/kit/controls.h";
        constexpr std::string_view FIELDS_H = "conjure/editor/kit/fields.h";
        constexpr std::string_view PICKER_H = "conjure/editor/kit/colour_picker.h";
        constexpr std::string_view POPUPS_H = "conjure/editor/kit/popups.h";
        constexpr std::string_view VIEWS_H = "conjure/editor/kit/views.h";
        constexpr std::string_view CONTAINERS_H = "conjure/editor/kit/containers.h";

        constexpr children_kind NO_CHILDREN = children_kind::NONE;
        constexpr children_kind WIDGETS = children_kind::WIDGETS;
        constexpr children_kind ITEMS = children_kind::ITEMS;

        constexpr std::array<widget_desc, 58> CATALOGUE = {{
            {"button", 1, widget_kind::BUTTON, {}, CONTROLS_H, "button_props", BUTTON_PROPS, PRESSED, NO_CHILDREN, {},
              "A button with optional icon, detail, shortcut, and chevron. Use the red ERR tone for loss or deletion.",
              "if (kit::button(\"layout\", {.label = \"Layout\", .detail = \"Default\", .dropdown = true})) { ... }"},
            {"icon_button", 1, widget_kind::ICON_BUTTON, {}, CONTROLS_H, "icon_button_props", ICON_BUTTON_PROPS,
              PRESSED, NO_CHILDREN, {}, "A borderless icon button, transparent at rest.",
              "if (kit::icon_button(\"add\", {.icon = \"action.add\", .label = \"Add entity\"})) { ... }"},
            {"toggle", 1, widget_kind::TOGGLE, {}, CONTROLS_H, "toggle_props", TOGGLE_PROPS, PRESSED, NO_CHILDREN, {},
              "An icon button with an on state in a tone.",
              "if (kit::toggle(\"move\", {.icon = \"tool.move\", .label = \"Move (W)\", .on = moving})) { ... }"},
            {"segmented", 1, widget_kind::SEGMENTED, {}, CONTROLS_H, "segmented_props", SEGMENTED_PROPS,
              SEGMENTED_EVENTS, ITEMS, SEGMENTED_ITEMS, "A row of exclusive choices on a sunken track.",
              "if (const auto picked = kit::segmented(\"mode\", {.items = modes, .selected = mode})) { ... }"},
            {"nav_row", 1, widget_kind::NAV_ROW, {}, CONTROLS_H, "nav_row_props", NAV_ROW_PROPS, PRESSED, NO_CHILDREN,
              {}, "One page in the list at a settings window's left.",
              "if (kit::nav_row(\"graphics\", {.label = \"Graphics\", .selected = shown})) { ... }"},
            {"choice_card", 1, widget_kind::CHOICE_CARD, {}, CONTROLS_H, "choice_card_props", CHOICE_CARD_PROPS,
              PRESSED, NO_CHILDREN, {}, "A choice shown as a card: its name over a picture the caller paints.",
              "if (kit::choice_card(\"origin\", {.label = \"Origin\", .selected = chosen})) { ... }"},
            {"checkbox", 1, widget_kind::CHECKBOX, {}, CONTROLS_H, "checkbox_props", CHECKBOX_PROPS, PRESSED,
              NO_CHILDREN, {}, "A checkbox with a tick and an optional label.",
              "if (kit::checkbox(\"grid\", {.label = \"Grid\", .checked = showGrid})) { showGrid = !showGrid; }"},
            {"pin_toggle", 1, widget_kind::PIN_TOGGLE, {}, CONTROLS_H, "pin_toggle_props", PIN_TOGGLE_PROPS, PRESSED,
              NO_CHILDREN, {}, "The persist pin: an outline pin off, a filled one on.",
              "if (kit::pin_toggle(\"pin\", {.label = \"Keep when play stops\", .on = pinned})) { ... }"},
            {"badge", 1, widget_kind::BADGE, {}, CONTROLS_H, "badge_props", BADGE_PROPS, {}, NO_CHILDREN, {},
              "A small pill of text in a tone.", "kit::badge({.text = \"4\", .emphasis = kit::tone::PERSIST});"},
            {"dot", 1, widget_kind::DOT, {}, CONTROLS_H, "dot_props", DOT_PROPS, {}, NO_CHILDREN, {},
              "A small round mark (a change in play, the online state).",
              "kit::dot({.colour = kit::colour_token::ONLINE});"},
            {"label", 1, widget_kind::LABEL, {}, CONTROLS_H, "label_props", LABEL_PROPS, {}, NO_CHILDREN, {},
              "A text in a type role and a colour.",
              "kit::label({.text = \"67 entities\", .role = kit::type_role::CAPTION});"},
            {"separator", 1, widget_kind::SEPARATOR, {}, CONTROLS_H, "separator_props", SEPARATOR_PROPS, {},
              NO_CHILDREN, {}, "A line between controls, or a rule across a region.", "kit::separator();"},
            {"dropdown", 1, widget_kind::DROPDOWN, {}, CONTROLS_H, "dropdown_props", DROPDOWN_PROPS, PRESSED,
              NO_CHILDREN, {}, "A label, the current value and a chevron that open the caller's menu.",
              "if (kit::dropdown(\"level\", {.value = \"All levels\", .open = menuOpen})) { ... }"},
            {"progress", 1, widget_kind::PROGRESS, {}, CONTROLS_H, "progress_props", PROGRESS_PROPS, {}, NO_CHILDREN,
              {}, "A progress bar, determinate or sweeping.", "kit::progress({.fraction = 0.42f, .label = \"42 %\"});"},
            {"sparkline", 1, widget_kind::SPARKLINE, {}, CONTROLS_H, "sparkline_props", SPARKLINE_PROPS, {},
              NO_CHILDREN, {}, "A line through recent values on a sunken box; a tooltip shows the value pointed at.",
              "kit::sparkline(\"frame\", {.values = frameTimes, .label = \"Frame\", .unit = \"ms\"});"},

            {"text_field", 1, widget_kind::TEXT_FIELD, {}, FIELDS_H, "text_field_props", TEXT_FIELD_PROPS,
              EDITED_EVENTS, NO_CHILDREN, {}, "A one-line text field, painted by the kit until it is edited.",
              "const kit::edit_result edit = kit::text_field(\"name\", name, {.role = kit::type_role::TITLE});"},
            {"search_field", 1, widget_kind::SEARCH_FIELD, {}, FIELDS_H, "search_field_props", SEARCH_FIELD_PROPS,
              EDITED_EVENTS, NO_CHILDREN, {}, "A text field with a search icon.",
              "(void) kit::search_field(\"filter\", filter, {.placeholder = \"Search entities\", .live = true});"},
            {"number_field", 1, widget_kind::NUMBER_FIELD, {}, FIELDS_H, "number_field_props", NUMBER_FIELD_PROPS,
              EDITED_EVENTS, NO_CHILDREN, {}, "A number that drags and edits as text.",
              "const kit::edit_result edit = kit::number_field(\"mass\", mass, {.minimum = 0.0});"},
            {"vector_field", 1, widget_kind::VECTOR_FIELD, {}, FIELDS_H, "vector_field_props", VECTOR_FIELD_PROPS,
              EDITED_EVENTS, NO_CHILDREN, {}, "Two to four number fields, each joined to its axis tag.",
              "const kit::edit_result edit = kit::vector_field(\"position\", position);"},
            {"angle_field", 1, widget_kind::VECTOR_FIELD, {}, FIELDS_H, "angle_field_props", ANGLE_FIELD_PROPS,
              EDITED_EVENTS, NO_CHILDREN, {}, "A vector field of angles in degrees.",
              "const kit::edit_result edit = kit::angle_field(\"rotation\", eulerDegrees);"},
            {"enum_field", 1, widget_kind::DROPDOWN, {}, FIELDS_H, "enum_field_props", ENUM_FIELD_PROPS, EDITED_EVENTS,
              NO_CHILDREN, {}, "A field-look dropdown whose list chooses one of its names.",
              "const kit::edit_result edit = kit::enum_field(\"mode\", selected, {.names = modeNames});"},
            {"reference_field", 1, widget_kind::TEXT_FIELD, {}, FIELDS_H, "reference_field_props",
              REFERENCE_FIELD_PROPS, EDITED_EVENTS, NO_CHILDREN, {}, "A reference shown by its name and icon.",
              "(void) kit::reference_field(\"target\", guid, {.icon = \"entity.scene\", .display = \"Board\"});"},
            {"colour_swatch", 1, widget_kind::COLOUR_SWATCH, {}, FIELDS_H, "colour_swatch_props",
              COLOUR_SWATCH_PROPS, EDITED_EVENTS, NO_CHILDREN, {}, "A colour's swatch that opens the colour picker.",
              "const kit::edit_result edit = kit::colour_swatch(\"tint\", tint);"},
            {"colour_field", 1, widget_kind::VECTOR_FIELD, COLOUR_FIELD_PARTS, FIELDS_H, "colour_field_props",
              COLOUR_FIELD_PROPS, EDITED_EVENTS, NO_CHILDREN, {}, "A colour's channels as numbers, then its swatch.",
              "const kit::edit_result edit = kit::colour_field(\"tint\", tint);"},
            {"asset_slot", 1, widget_kind::ASSET_SLOT, {}, FIELDS_H, "asset_slot_props", ASSET_SLOT_PROPS,
              EDITED_EVENTS, NO_CHILDREN, {}, "A thumbnail and an asset path field.",
              "(void) kit::asset_slot(\"texture\", path, {.placeholder = \"None\"});"},
            {"path_field", 1, widget_kind::TEXT_FIELD, PATH_PARTS, FIELDS_H, "path_field_props", PATH_FIELD_PROPS,
              EDITED_EVENTS, NO_CHILDREN, {}, "A path typed, or chosen with the system's dialog through \"...\".",
              "(void) kit::path_field(\"folder\", folder, {.kind = kit::path_kind::PICK_FOLDER});"},

            {"colour_picker", 1, widget_kind::COLOUR_PICKER, COLOUR_PICKER_PARTS, PICKER_H, "colour_picker_props",
              COLOUR_PICKER_PROPS, EDITED_EVENTS, NO_CHILDREN, {},
              "A saturation and value area, hue and alpha strips, a hex field and the channels.",
              "const kit::edit_result edit = kit::colour_picker(\"picker\", colour, {.before = opened});"},
            {"gradient_stops", 1, widget_kind::GRADIENT, GRADIENT_PARTS, PICKER_H, "gradient_stops_props",
              GRADIENT_STOPS_PROPS, EDITED_EVENTS, NO_CHILDREN, {},
              "A gradient's bar with a handle per stop and the selected stop's colour and position.",
              "const kit::edit_result edit = kit::gradient_stops(\"fill\", stops);"},

            {"menu_bar", 1, widget_kind::CONTAINER, {}, POPUPS_H, "", {}, {}, WIDGETS, {},
              "The main menu bar across the top of the viewport; its children are menus.",
              "const kit::menu_bar bar = {}; if (bar.open()) { ... }"},
            {"menu", 1, widget_kind::MENU, {}, POPUPS_H, "menu_props", MENU_PROPS, {}, WIDGETS, {},
              "A menu's title in a menu bar, or a submenu's row; its children are menu items.",
              "const kit::menu file(\"file\", {.label = \"File\"}); if (file.open()) { ... }"},
            {"menu_item", 1, widget_kind::MENU_ITEM, {}, POPUPS_H, "menu_item_props", MENU_ITEM_PROPS, PRESSED,
              NO_CHILDREN, {}, "A menu item: an icon, the label, a shortcut or a detail, and a tick.",
              "if (kit::menu_item(\"save\", {.label = \"Save\", .shortcut = \"Ctrl+S\"})) { ... }"},
            {"menu_separator", 1, widget_kind::SEPARATOR, {}, POPUPS_H, "", {}, {}, NO_CHILDREN, {},
              "A line between groups of a menu's items, or a bar between a menu bar's titles.",
              "kit::menu_separator();"},
            {"popup_menu", 1, widget_kind::CUSTOM, {}, POPUPS_H, "popup_menu_props", POPUP_MENU_PROPS, {}, WIDGETS,
              {}, "A menu that opens under its opener; its children are menu items.",
              "const kit::popup_menu menu(\"layout_menu\"); if (menu.open()) { ... }"},
            {"context_menu", 1, widget_kind::CUSTOM, {}, POPUPS_H, "context_menu_props", CONTEXT_MENU_PROPS, {},
              WIDGETS, {}, "A menu a right click opens over an item or a window.",
              "const kit::context_menu menu(\"row_menu\"); if (menu.open()) { ... }"},
            {"popup_list", 1, widget_kind::LIST_ROW, {}, POPUPS_H, "popup_list_props", POPUP_LIST_PROPS,
              POPUP_LIST_EVENTS, ITEMS, POPUP_LIST_ITEMS, "A list of rows under its opener.",
              "if (const auto row = kit::popup_list(\"scenes\", rows, {.empty = \"No scenes\"})) { ... }"},
            {"modal_dialog", 1, widget_kind::DIALOG, {}, POPUPS_H, "dialog_props", DIALOG_PROPS, DIALOG_EVENTS,
              WIDGETS, {}, "A title, its content, and a row of buttons. Enter never confirms a deletion.",
              "kit::modal_dialog dialog(\"save\", {.title = \"Unsaved Changes\"}); if (dialog.open()) { ... }"},
            {"tooltip", 1, widget_kind::LABEL, {}, POPUPS_H, "", TOOLTIP_PROPS, {}, NO_CHILDREN, {},
              "A tooltip over the item submitted before it.", "(void) kit::tooltip(\"Frame the selection (F)\");"},
            {"show_tooltip", 1, widget_kind::LABEL, {}, POPUPS_H, "", SHOW_TOOLTIP_PROPS, {}, NO_CHILDREN, {},
              "A tooltip at the pointer now, for a widget that decides what it explains, once kit::tooltip_due "
              "says the tooltip rule lets it show.",
              "if (overHint && kit::tooltip_due()) { kit::show_tooltip(row.hint); }"},

            {"tree_view", 1, widget_kind::CONTAINER, TREE_PARTS, VIEWS_H, "tree_view_props", TREE_VIEW_PROPS,
              TREE_VIEW_EVENTS, ITEMS, TREE_VIEW_ITEMS, "A clipped tree of rows: selection, keys, drops.",
              "kit::tree_view tree(\"entities\", {.rows = count}); while (tree.step()) { ... }"},
            {"grid_view", 1, widget_kind::CONTAINER, GRID_PARTS, VIEWS_H, "grid_view_props", GRID_VIEW_PROPS,
              GRID_VIEW_EVENTS, ITEMS, GRID_VIEW_ITEMS, "A clipped grid of tiles.",
              "kit::grid_view grid(\"assets\", {.tiles = count}); while (grid.step()) { ... }"},
            {"list_view", 1, widget_kind::CONTAINER, LIST_PARTS, VIEWS_H, "list_view_props", LIST_VIEW_PROPS,
              LIST_VIEW_EVENTS, ITEMS, LIST_VIEW_ITEMS, "A clipped list of log lines or history entries.",
              "kit::list_view lines(\"lines\", {.rows = count, .follow = true}); while (lines.step()) { ... }"},
            {"table_view", 1, widget_kind::CONTAINER, TABLE_PARTS, VIEWS_H, "table_view_props", TABLE_VIEW_PROPS,
              TABLE_VIEW_EVENTS, ITEMS, TABLE_VIEW_ITEMS, "A clipped table with header cells; its rows are table rows.",
              "kit::table_view table(\"assets\", {.columns = columns, .rows = count}); while (table.step()) { ... }"},
            {"table_row", 1, widget_kind::TABLE_ROW, {}, VIEWS_H, "table_row_props", TABLE_ROW_PROPS,
              TABLE_ROW_EVENTS, WIDGETS, {}, "A table's row; its children are the widgets of its cells.",
              "kit::table_row row(table, index, {.selected = chosen}); kit::label({...}, row.cell(0));"},
            {"split_view", 1, widget_kind::SEPARATOR, {}, VIEWS_H, "split_view_props", SPLIT_VIEW_PROPS,
              SPLIT_VIEW_EVENTS, WIDGETS, {}, "Two panes side by side with a divider that drags.",
              "kit::split_view split(\"folders\"); /* first pane */ split.second(); /* second pane */"},
            {"empty_state", 1, widget_kind::EMPTY_STATE, {}, VIEWS_H, "empty_state_props", EMPTY_STATE_PROPS, PRESSED,
              NO_CHILDREN, {}, "A view's empty state: an icon, a line and an action.",
              "if (kit::empty_state(\"no_match\", {.text = \"No match\", .action = \"Clear filter\"})) { ... }"},

            {"viewport_bar", 1, widget_kind::CUSTOM, {}, CONTAINERS_H, "", VIEWPORT_BAR_PROPS, {}, WIDGETS, {},
              "A bar along the top or the bottom of the viewport (the toolbar, the status bar).",
              "const kit::viewport_bar bar(\"##status\", kit::bar_edge::BOTTOM, height); ..."},
            {"screen", 1, widget_kind::CUSTOM, {}, CONTAINERS_H, "screen_props", SCREEN_PROPS, {}, WIDGETS, {},
              "A whole-viewport screen with a centred column (the start screen).",
              "const kit::screen start(\"##start\", {.columnWidth = 640.0f}); ..."},
            {"toolbar_strip", 1, widget_kind::CONTAINER, {}, CONTAINERS_H, "", TOOLBAR_STRIP_PROPS, {}, WIDGETS, {},
              "A row of controls with gaps and spacers (a toolbar, a panel's tool row).",
              "kit::toolbar_strip strip(\"tools\", kit::strip_size::TOOL); ..."},
            {"toolbar_group", 1, widget_kind::CUSTOM, {}, CONTAINERS_H, "", TOOLBAR_GROUP_PROPS, {}, WIDGETS, {},
              "Controls joined on a sunken track inside a toolbar strip.",
              "const kit::toolbar_group play(strip); ..."},
            {"status_strip", 1, widget_kind::CONTAINER, {}, CONTAINERS_H, "", {}, {}, ITEMS, STATUS_STRIP_ITEMS,
              "The status bar's segments, leading and trailing.",
              "kit::status_strip strip(\"status\"); strip.segment({.text = \"Ready\"});"},
            {"panel_shell", 1, widget_kind::CONTAINER, {}, CONTAINERS_H, "", PANEL_SHELL_PROPS, {}, WIDGETS, {},
              "A panel's body: its window, header actions, strips, scrolling content and footer.",
              "kit::panel_shell shell(chrome); if (shell.begin() && shell.begin_content()) { ... }"},
            {"property_grid", 1, widget_kind::CUSTOM, {}, CONTAINERS_H, "property_grid_props",
              PROPERTY_GRID_PROPS, {}, WIDGETS, {}, "A grid of property sections, rows and groups (the inspector).",
              "kit::property_grid grid(\"components\"); ..."},
            {"property_section", 1, widget_kind::SECTION, {}, CONTAINERS_H, "property_section_props",
              PROPERTY_SECTION_PROPS, SECTION_EVENTS, WIDGETS, {},
              "A collapsible section with a header: a chevron, an icon, the title, a pin and a checkbox.",
              "kit::property_section section(grid, \"transform\", {.title = \"Transform\"}); ..."},
            {"property_row", 1, widget_kind::PROPERTY_ROW, {}, CONTAINERS_H, "property_row_props",
              PROPERTY_ROW_PROPS, ROW_EVENTS, WIDGETS, {},
              "A property's row: a status column (pin or change dot), the label, the values.",
              "kit::property_row row(section, \"position\", {.label = \"Position\"}); ..."},
            {"property_group", 1, widget_kind::PROPERTY_GROUP, {}, CONTAINERS_H, "property_group_props",
              PROPERTY_GROUP_PROPS, GROUP_EVENTS, WIDGETS, {}, "A collapsible row for a struct or a list.",
              "kit::property_group group(section, \"scripts\", {.label = \"Scripts\", .detail = \"2 items\"}); ..."},
            {"overlay_card", 1, widget_kind::OVERLAY, {}, CONTAINERS_H, "overlay_card_props", OVERLAY_CARD_PROPS, {},
              ITEMS, OVERLAY_ITEMS, "A chip or card of text spans over a picture.",
              "kit::overlay_card stats(\"stats\", {.anchor = {.area = view}}); stats.span({.text = \"60 fps\"});"},
            {"banner", 1, widget_kind::OVERLAY, {}, CONTAINERS_H, "banner_props", BANNER_PROPS, {}, ITEMS,
              OVERLAY_ITEMS, "A tone's banner of spans, in the flow or over a picture.",
              "kit::banner prefab(\"prefab\"); prefab.span({.text = \"Prefab instance\"});"},
            {"picture", 1, widget_kind::PICTURE, {}, CONTAINERS_H, "picture_props", PICTURE_PROPS, PICTURE_EVENTS,
              NO_CHILDREN, {}, "A texture on a backdrop that may take the pointer (the Scene and Game views).",
              "const kit::picture_reply view = kit::picture(\"scene\", {.texture = sceneTexture});"},
        }};

        constexpr std::array<std::string_view, 16> PROP_KIND_NAMES = {
            "string", "icon", "bool", "integer", "number", "enum", "flags", "tone", "colour_token", "metric",
            "type_role", "colour", "vector", "rect", "list", "record",
        };

        constexpr std::array<std::string_view, 3> CHILDREN_KIND_NAMES = {"none", "widgets", "items"};
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Names and lookups

    std::string_view to_string(prop_kind kind) noexcept {
        const usize index = static_cast<usize>(kind);
        return index < PROP_KIND_NAMES.size() ? PROP_KIND_NAMES[index] : std::string_view();
    }

    std::string_view to_string(children_kind kind) noexcept {
        const usize index = static_cast<usize>(kind);
        return index < CHILDREN_KIND_NAMES.size() ? CHILDREN_KIND_NAMES[index] : std::string_view();
    }

    std::span<const widget_desc> widget_catalogue() noexcept {
        return CATALOGUE;
    }

    const widget_desc *find_widget_desc(std::string_view name) noexcept {
        for (const widget_desc &widget : CATALOGUE) {
            if (widget.name == name) {
                return &widget;
            }
        }
        return nullptr;
    }

    const prop_desc *find_prop(const widget_desc &widget, std::string_view name) noexcept {
        for (const prop_desc &prop : widget.props) {
            if (prop.name == name) {
                return &prop;
            }
        }
        return nullptr;
    }
}
