#pragma once

#include "conjure/editor/kit/record.h"

#include "conjure/core/api.h"
#include "conjure/core/enum_flags.h"
#include "conjure/core/types.h"

#include <span>
#include <string_view>

// The widget catalogue (docs/design/04b_editor_widget_kit.md 3.16.9, "authoring readiness"): one description per kit
// widget, as data. A description names the widget (its C++ function or class), its version, the kind the frame record
// holds for it and the kinds of the parts it records, its props with their kind, default, enumeration values and the
// bindable and two-way flags, the events it reports, the children it holds, a summary and an example. The authoring
// concepts of 18_editor_ui_authoring.md (a palette, property editors, a document validator, a generated schema) and
// the Widget gallery are drawn from it.
//
// The props of a widget with a props struct are that struct's members in declaration order, followed by the
// arguments its free function takes besides the key and the props (the value a field edits: prop_flags::ARGUMENT);
// a container that takes no props struct describes its constructor's arguments. Neither describes the key (a bar's or
// a screen's window name included), the optional placement rectangle a widget's function takes last (where a layout
// host has not placed it: the layout's, not the widget's) or the parent a part is placed in (a toolbar group's strip,
// a property row's section: its place in a document). An argument without a C++ default is REQUIRED: a document gives
// it, and its default is "". A default is written as text:
//
//   STRING, ICON        the text itself ("" for none)              BOOL         "true" or "false"
//   INTEGER, NUMBER     decimal, "inf" and "-inf" for no limit     ENUM         the value's name, from 'values'
//   FLAGS               the set bits' names joined by '|', in bit order ('values' names bit 0 first); "none"
//   TONE, COLOUR_TOKEN, METRIC, TYPE_ROLE   the token's name (to_string in tokens.h)
//   VECTOR              "(x, y)"                                   LIST         "[]" for an empty list
//   RECORD              "{}" for a default record (row_marks, an anchor, the props of a part)
//   anything NULLABLE   "none" while it holds nothing; COLOUR and RECT props are nullable and hold nothing by default
//
// Enumeration and flag names are the C++ enumerators in lower snake case ("framed", "read_only"). Every name is
// stable: a change a document could notice moves the widget's version. Thread-safe (constant data).

namespace conjure::editor::kit {

    /// <summary>
    /// What a prop holds.
    /// </summary>
    enum class prop_kind : u8 {
        STRING = 0,         // a text shown or edited (TEXT is a Windows macro)
        ICON,               // an icon name of the kit's registry (icons.h)
        BOOL,
        INTEGER,
        NUMBER,
        ENUM,               // one of 'values'
        FLAGS,              // a set of 'values'
        TONE,               // a tone (tokens.h)
        COLOUR_TOKEN,       // a colour token (tokens.h)
        METRIC,             // a metric token (tokens.h)
        TYPE_ROLE,          // a type role (tokens.h)
        COLOUR,             // a colour value
        VECTOR,             // two numbers
        RECT,               // a rectangle in pixels
        LIST,               // a list of values or of child items
        RECORD              // a record of its own (row_marks, an anchor, a part's props)
    };

    /// <summary>
    /// The kind's name in lower snake case ("colour_token"); "" outside the enumeration.
    /// </summary>
    [[nodiscard]] CONJURE_API std::string_view to_string(prop_kind kind) noexcept;

    /// <summary>
    /// How a prop takes part in a document.
    /// </summary>
    enum class prop_flags : u8 {
        NONE = 0,
        BINDABLE = 1 << 0,  // may follow a data source (a value, a state, a text); otherwise a design choice
        TWO_WAY = 1 << 1,   // the widget writes it back (an edit, a press that turns it over, a choice)
        NULLABLE = 1 << 2,  // may hold nothing ("none")
        ARGUMENT = 1 << 3,  // an argument of the widget's function, not a member of its props struct
        REQUIRED = 1 << 4   // an argument without a default, which a document must give (its default is "")
    };
    CONJURE_ENUM_FLAGS(prop_flags);

    /// <summary>
    /// One prop of a widget or of a child item.
    /// </summary>
    struct prop_desc {
        std::string_view name = {};                     // the member's or argument's name ("label")
        prop_kind kind = prop_kind::STRING;
        std::string_view defaultValue = {};             // as text (see the file's comment)
        std::span<const std::string_view> values = {};  // ENUM and FLAGS: the names, in enumerator or bit order
        prop_flags flags = prop_flags::NONE;
        std::string_view summary = {};

        /// <summary>
        /// True when 'flags' holds every bit of 'flag'.
        /// </summary>
        [[nodiscard]] constexpr bool has(prop_flags flag) const noexcept {
            return (flags & flag) == flag;
        }
    };

    /// <summary>
    /// Something a widget reports in the frame it happens.
    /// </summary>
    struct event_desc {
        std::string_view name = {};                     // "pressed", "committed"
        std::string_view summary = {};
    };

    /// <summary>
    /// What a widget holds.
    /// </summary>
    enum class children_kind : u8 {
        NONE = 0,           // nothing
        WIDGETS,            // any kit widgets, submitted while it is open
        ITEMS               // child items of the types its 'items' describe
    };

    /// <summary>
    /// The kind's name in lower snake case ("widgets"); "" outside the enumeration.
    /// </summary>
    [[nodiscard]] CONJURE_API std::string_view to_string(children_kind kind) noexcept;

    /// <summary>
    /// A type of child item a widget holds (a tree's rows, a status strip's segments).
    /// </summary>
    struct item_desc {
        std::string_view name = {};                     // the item's C++ type ("tree_row")
        std::span<const prop_desc> props = {};          // its members, in declaration order
        std::string_view summary = {};
    };

    /// <summary>
    /// One kit widget.
    /// </summary>
    struct widget_desc {
        std::string_view name = {};                     // the widget's function or class ("button", "tree_view")
        u32 version = 1;
        widget_kind kind = widget_kind::CUSTOM;         // what the frame record holds for the widget itself; CUSTOM:
                                                        // nothing (a frame or a popup around what it holds)
        std::span<const widget_kind> parts = {};        // the kinds of the parts it records (a tree's rows)
        std::string_view header = {};                   // the public header ("conjure/editor/kit/controls.h")
        std::string_view propsType = {};                // its props struct; "" when it takes constructor arguments
        std::span<const prop_desc> props = {};
        std::span<const event_desc> events = {};
        children_kind children = children_kind::NONE;
        std::span<const item_desc> items = {};          // ITEMS: the item types it holds
        std::string_view summary = {};
        std::string_view example = {};                  // a C++ use, as a panel writes it
    };

    /// <summary>
    /// Every widget's description, in the order of the headers (controls, fields, the colour picker, popups, views,
    /// containers). The names are unique.
    /// </summary>
    [[nodiscard]] CONJURE_API std::span<const widget_desc> widget_catalogue() noexcept;

    /// <summary>
    /// The description of a widget by name; nullptr when the catalogue has none.
    /// </summary>
    [[nodiscard]] CONJURE_API const widget_desc *find_widget_desc(std::string_view name) noexcept;

    /// <summary>
    /// A widget's prop by name; nullptr when it has none of that name.
    /// </summary>
    [[nodiscard]] CONJURE_API const prop_desc *find_prop(const widget_desc &widget, std::string_view name) noexcept;
}
