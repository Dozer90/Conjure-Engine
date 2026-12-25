#pragma once

#include "conjure/editor/kit/containers.h"

#include <string_view>

// The context menu of a property row that hands out the property's exact name: people read a label and its help, while
// a script, a command or the project file needs the name itself.

namespace conjure::editor::ui {

    /// <summary>
    /// The menu's key in the row's id scope, and its entries: a component's field, and a setting of project.json.
    /// </summary>
    inline constexpr std::string_view COPY_NAME_MENU_KEY = "copy_name";
    inline constexpr std::string_view COPY_FIELD_NAME_ITEM = "Copy field name";
    inline constexpr std::string_view COPY_SETTING_NAME_ITEM = "Copy name in project.json";

    /// <summary>
    /// Draws the menu a right click on the row opened ('requested': the row's menu_requested()), holding 'item', which
    /// copies 'name'. Call it after the row's values.
    /// </summary>
    void draw_copy_name_menu(bool requested, std::string_view item, std::string_view name);

    /// <summary>
    /// The entry alone, for a row whose menu has others.
    /// </summary>
    void copy_name_item(std::string_view item, std::string_view name);
}
