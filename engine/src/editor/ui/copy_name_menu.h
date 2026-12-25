#pragma once

#include "conjure/editor/ui/property_drawer.h"

#include <string_view>

// The context menu of a property row. It hands out the property's exact name: people read a label and its help, while
// a script, a command or the project file needs the name itself. A row of the Inspector pins its value there too.

namespace conjure::editor::ui {

    /// <summary>
    /// The menu's key in the row's id scope, and its entries: a component's field, and a setting of project.json.
    /// </summary>
    inline constexpr std::string_view COPY_NAME_MENU_KEY = "copy_name";
    inline constexpr std::string_view COPY_FIELD_NAME_ITEM = "Copy field name";
    inline constexpr std::string_view COPY_SETTING_NAME_ITEM = "Copy name in project.json";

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
    /// Draws the menu a right click on the row opened ('requested': the row's menu_requested()), holding 'item', which
    /// copies 'name'. Call it after the row's values.
    /// </summary>
    void draw_copy_name_menu(bool requested, std::string_view item, std::string_view name);

    /// <summary>
    /// The menu of a component's field: "Copy field name", which copies 'name', and while the row can be pinned
    /// (marks.marks.pinnable: the game runs) the pin of its value. That is UNPIN_VALUE_ITEM while the whole value is
    /// pinned, greyed with the pin's label as its tooltip where a wider pin keeps it, otherwise marks.pinItem, or
    /// PIN_VALUE_ITEM where that is empty. True in the frame it is chosen: the caller acts as on a press of the row's
    /// pin.
    /// </summary>
    [[nodiscard]] bool draw_field_menu(bool requested, std::string_view name, const property_field_marks &marks);

    /// <summary>
    /// The entry alone, for a row whose menu has others.
    /// </summary>
    void copy_name_item(std::string_view item, std::string_view name);
}
