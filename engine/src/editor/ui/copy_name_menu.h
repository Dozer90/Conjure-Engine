#pragma once

#include "conjure/editor/ui/property_drawer.h"

#include "conjure/core/json/document.h"
#include "conjure/core/json/value.h"

#include <functional>
#include <optional>
#include <span>
#include <string_view>

// The context menu of a property row. It resets, copies and pastes the row's value, shows it in another form, pins it
// while the game runs and hands out the property's exact name: people read a label and its help, while a script, a
// command or the project file needs the name itself.

namespace conjure::editor::ui {

    /// <summary>
    /// The menu's key in the row's id scope, and its entries that copy a name: a component's field, and a setting of
    /// project.json.
    /// </summary>
    inline constexpr std::string_view COPY_NAME_MENU_KEY = "copy_name";
    inline constexpr std::string_view COPY_FIELD_NAME_ITEM = "Copy field name";
    inline constexpr std::string_view COPY_SETTING_NAME_ITEM = "Copy name in project.json";

    /// <summary>
    /// The entries of a field's menu that act on its value.
    /// </summary>
    inline constexpr std::string_view RESET_VALUE_ITEM = "Reset to default";
    inline constexpr std::string_view COPY_VALUE_ITEM = "Copy value";
    inline constexpr std::string_view PASTE_VALUE_ITEM = "Paste value";

    /// <summary>
    /// The entry of a field's menu while the game runs: the pin of the row's whole value, as its status column shows
    /// it.
    /// </summary>
    inline constexpr std::string_view PIN_VALUE_ITEM = "Pin value";
    inline constexpr std::string_view UNPIN_VALUE_ITEM = "Unpin value";

    /// <summary>
    /// The entry instead of PIN_VALUE_ITEM where any pin keeps the whole component (one added during play).
    /// </summary>
    inline constexpr std::string_view PIN_COMPONENT_ITEM = "Pin component";

    /// <summary>
    /// What a person asked of a row or a group of rows this frame: its menu, or by Shift + click its value copied or
    /// pasted over.
    /// </summary>
    struct row_clicks {
        bool menu = false;
        bool copy = false;
        bool paste = false;
    };

    /// <summary>
    /// The clicks of a kit::property_row (once its values are submitted) or a kit::property_group.
    /// </summary>
    template <typename Row>
    [[nodiscard]] row_clicks clicks_of(const Row &row) {
        return {.menu = row.menu_requested(), .copy = row.copy_requested(), .paste = row.paste_requested()};
    }

    /// <summary>
    /// What a field's menu shows. The views and references must outlive the call.
    /// </summary>
    struct field_menu {
        std::string_view name = {};             // what COPY_FIELD_NAME_ITEM copies
        const property_field_marks &marks;
        core::json::value value = {};           // the field's value, which COPY_VALUE_ITEM copies as JSON
        bool resets = false;                    // RESET_VALUE_ITEM would change the value; false: greyed
        // Whether the field takes a value; empty: none, so nothing is pasted and the clipboard is not read.
        const std::function<bool(const core::json::value &)> &fits;
        std::span<const value_form> forms = {}; // the forms the value has; the menu offers those it does not show
        std::string_view form = {};             // the id of the one it shows
    };

    /// <summary>
    /// What was chosen: the caller writes the value and keeps the form.
    /// </summary>
    struct field_menu_reply {
        bool pin = false;                       // the pin's entry: act as on a press of the row's pin
        bool reset = false;
        std::optional<core::json::document> pasted = std::nullopt;     // the clipboard's value, which fits
        std::string_view form = {};             // the id of the form chosen; empty: none
    };

    /// <summary>
    /// Draws the menu a right click on the row opened ('requested': the row's menu_requested()), holding 'item', which
    /// copies 'name'. Call it after the row's values.
    /// </summary>
    void draw_copy_name_menu(bool requested, std::string_view item, std::string_view name);

    /// <summary>
    /// The menu of a component's field, and its Shift + clicks, which do what the menu's Copy value and Paste value do:
    /// RESET_VALUE_ITEM, COPY_VALUE_ITEM, PASTE_VALUE_ITEM (greyed unless the clipboard held a value the field takes
    /// when the menu opened), the forms the value is not shown in, COPY_FIELD_NAME_ITEM and, while the row can be
    /// pinned (marks.marks.pinnable: the game runs), the pin of its value. That is UNPIN_VALUE_ITEM while the whole
    /// value is pinned, greyed with the pin's label as its tooltip where a wider pin keeps it, otherwise marks.pinItem,
    /// or PIN_VALUE_ITEM where that is empty. The clipboard is read when the menu opens and when a value is pasted.
    /// Call it after the row's values.
    /// </summary>
    [[nodiscard]] field_menu_reply draw_field_menu(const row_clicks &clicks, const field_menu &menu);

    /// <summary>
    /// The entry alone, for a row whose menu has others.
    /// </summary>
    void copy_name_item(std::string_view item, std::string_view name);
}
