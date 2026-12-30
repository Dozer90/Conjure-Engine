#pragma once

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    #include "conjure/editor/ui/property_drawer.h"

    #include "conjure/core/json/document.h"
    #include "conjure/scripting/script_class_registry.h"

    #include <string>
    #include <string_view>
    #include <vector>
#endif

// What the Inspector lists of a script, and what an edit of that list leaves in the entity: the values by field name,
// as its rows show them. An entity holds only its own values. Every other field follows the script's code.

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
namespace conjure::engine {
    class project;
}

namespace conjure::editor {
    class editor_context;
    struct script_section;
}

namespace conjure::editor::ui {

    /// <summary>
    /// The class of a script and its fields, as the last loaded build has them while the next one is being compiled.
    /// nullptr where none has been compiled yet.
    /// </summary>
    [[nodiscard]] const scripting::script_class_info *script_class_of(editor_context &context, u64 hash);

    /// <summary>
    /// Another number each time script_class_of may answer differently: a build loads without an edit of the scene.
    /// </summary>
    [[nodiscard]] u64 script_class_revision(editor_context &context);

    // Stable across reloads that leave a field's kind and list element kind unchanged.
    [[nodiscard]] u32 field_shape(const scripting::script_field_info *field) noexcept;

    /// <summary>
    /// True where a field without a value of the entity's own has the one of the script's code: in a stopped scene,
    /// unless the script is missing.
    /// </summary>
    [[nodiscard]] bool follows_code(editor_context &context, u64 hash);

    /// <summary>
    /// What the Inspector calls a script. The texts are views into the section and the stored name.
    /// </summary>
    struct script_names {
        bool missing = false;
        std::string_view full = {};         // of the class, with its namespace; "" when nobody knows it
        std::string_view nameSpace = {};
        std::string_view title = {};
    };

    /// <summary>
    /// The names of a script by what script_build knows of it (nullptr: nothing, as without a project) and the class
    /// name an entity stores.
    /// </summary>
    [[nodiscard]] script_names script_names_of(const script_section *status, std::string_view stored);

    /// <summary>
    /// The rows of a script's section.
    /// </summary>
    struct script_rows {
        core::json::document shown = core::json::document::object();    // the values by field name, in its order
        std::vector<std::string> readOnly = {};                         // the names of those that take no edit
    };

    /// <summary>
    /// What a script's section lists of 'own', the fields its entry holds: they alone without 'defaults' (a running
    /// script holds every field of its class), with it every field of the class, at the class default where the
    /// entry holds none or one that does not fit. A field with [HideInInspector] is never listed; a held one the
    /// class does not have is, and all of them are without a class. The class's fields come in the order of its C#
    /// code, base classes first (#432), then the others by name. Unknown defaults remain read-only.
    /// </summary>
    [[nodiscard]] script_rows script_rows_of(
      const scripting::script_class_info *type,
      const core::json::value &own,
      bool defaults
    );

    /// <summary>
    /// Field details from a script's class, including list elements, asset types, help and bounds. A field the
    /// class no longer has (nullptr) keeps only what its stored shape says.
    /// </summary>
    [[nodiscard]] json_member_info script_member_info(
      const scripting::script_field_info *field, const engine::project *project
    );

    /// <summary>
    /// Bound only what was pasted. An edit to one item must leave even an out-of-range neighbour alone.
    /// Keep integer input in its own domain, including the low bits of a long beyond double precision.
    /// </summary>
    [[nodiscard]] bool prepare_script_paste(const scripting::script_field_info &field, core::json::document &part);

    /// <summary>
    /// True when 'item' may be pasted over the value of this field: one a script reads as the field's
    /// (is_value_compatible), and for a whole number one that is whole and in its range.
    /// </summary>
    [[nodiscard]] bool fits_script_field(const scripting::script_field_info &field, const core::json::value &item);

    /// <summary>
    /// The values a script's fields start with in its code, by name and as the rows show them. A field nobody sees,
    /// or whose default is not known, is not in it.
    /// </summary>
    [[nodiscard]] core::json::document script_defaults(const scripting::script_class_info *type);

    /// <summary>
    /// The values an entity holds of its own once its rows went from 'shown' to 'edited'. Only what was edited becomes
    /// its own: a default written with it would no longer follow the script's code. 'codeValues' (script_defaults) is
    /// for a Reset: a field back at its value there leaves 'own', so it follows the code again. A running script holds
    /// every field, so there the value is written and 'codeValues' stays nullptr.
    /// </summary>
    [[nodiscard]] core::json::document own_fields_after(
      const scripting::script_class_info *type,
      const core::json::value &own,
      const core::json::document &shown,
      const core::json::document &edited,
      const core::json::document *codeValues
    );
}
#endif
