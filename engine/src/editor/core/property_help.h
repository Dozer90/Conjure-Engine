#pragma once

#include <string_view>

// The help a person reads on a property's name: what changing it does, in one to three short sentences. The texts live
// in one place, property_help_texts.h: those of the Inspector's component fields, of the render settings (the same in a
// component and in Project Settings), of the project settings, and of the preferences. They stay in the editor, as a
// tooltip beside a field's reflection would be in every exported game. A field a game's own module describes keeps its
// tooltip attribute, which shows where the table has no text. The Inspector and the reflection commands ask here.

namespace conjure::core::reflect {
    struct field_info;
    struct type_info;
}

namespace conjure::editor::help {

    /// <summary>
    /// The help of a reflected field: the built-in text of the type's registered name and the field's name, else the
    /// field's own tooltip attribute (a module's component), else "". Valid as long as 'field' is.
    /// </summary>
    [[nodiscard]] std::string_view field_text(
      const core::reflect::type_info &type,
      const core::reflect::field_info &field
    ) noexcept;

    /// <summary>
    /// The help of a project setting: 'section' is the settings object holding it ("window", "rendering.defaults"; ""
    /// for the project's own members and its folder) and 'key' its name there; "" as the key is every entry of a list
    /// ("layers"). "" for one without a text (a module's own section).
    /// </summary>
    [[nodiscard]] std::string_view setting_text(std::string_view section, std::string_view key) noexcept;

    /// <summary>
    /// The help of a user preference by its member of editor.preferences.get ("undoSteps"); "" for one without a text.
    /// </summary>
    [[nodiscard]] std::string_view preference_text(std::string_view key) noexcept;
}
