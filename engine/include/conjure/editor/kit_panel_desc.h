#pragma once

#include "conjure/core/string_id.h"

#include <type_traits>

// The front-door records of module-authored editor UI (docs/design/04b_editor_widget_kit.md 3.16.9): a panel drawn with
// the widget kit, an icon for the kit's registry and a property drawer for a reflected type. Like panel_desc they are
// trivially copyable extension records a module registers (module_registrar::register_extension) and the runtime
// ignores. The editor's module consumer copies each one at attach (its texts into strings of its own, so the editor
// never reads the module's text again), removes it on detach and makes it again on a reload (the code sweep F116
// pattern), and the editor calls a module's callbacks only while it draws that module's panel or row.
//
// Module code never receives the ImGui context: a panel or a drawer draws with the kit alone (conjure/editor/kit/kit.h)
// in the shell or the row it is handed, and cannot restyle a kit widget (04_editor.md 3.15). The legacy panel_desc,
// whose callback takes the raw ImGui context, still loads: it is drawn in COMPAT, with stock ImGui in the kit's nearest
// look, and is deprecated.
//
// No kit header is included (the kit's types are forward-declared), so the records stay in editor_core, which builds
// without ImGui (04_editor.md D1).

namespace conjure::core::json {
    class document;
}

namespace conjure::editor::kit {
    class panel_shell;
    class property_row;
}

namespace conjure::editor {

    /// <summary>
    /// Draws a module panel's body with the kit, every frame the panel's window shows its contents. 'shell' has begun
    /// the window, so the callback may add header actions, open the scrolling content (begin_content) and show a
    /// footer. Main thread, inside an ImGui frame, with the kit context current.
    /// </summary>
    using kit_panel_draw_fn = void (*)(kit::panel_shell *shell, void *userData);

    /// <summary>
    /// A panel drawn with the widget kit. The editor registers it as "<module>.<name>", the identity of its window and
    /// its key in the saved layout, so a new title keeps its place; the Window menu lists it by its title.
    /// </summary>
    struct kit_panel_desc {
        static constexpr core::string_id EXTENSION_POINT{"editor.kit_panel"};

        const char *name = nullptr;             // unique among the module's panels
        const char *title = nullptr;            // the tab's title and the Window menu's label
        const char *icon = nullptr;             // the tab's 12 px icon in the kit's registry; nullptr: none
        kit_panel_draw_fn draw = nullptr;
        void *userData = nullptr;
        bool openByDefault = true;
    };

    static_assert(std::is_trivially_copyable_v<kit_panel_desc>, "kit_panel_desc crosses the module ABI");

    /// <summary>
    /// An icon added to the kit's registry while its module is loaded, under its name, for the module's panels (their
    /// tab icon) and widgets. The SVG is the kit's subset (04b 3.16.6); a file the kit refuses, or a built-in icon's
    /// name, is left out with a WARN, and a widget drawing it shows the crossed box. A name another attached module
    /// registers fails the attach with REGISTRATION_CONFLICT.
    /// </summary>
    struct kit_icon_desc {
        static constexpr core::string_id EXTENSION_POINT{"editor.kit_icon"};

        const char *name = nullptr;             // unique among the module's icons ("my_module.spline")
        const char *svg = nullptr;              // the icon's SVG text
    };

    static_assert(std::is_trivially_copyable_v<kit_icon_desc>, "kit_icon_desc crosses the module ABI");

    /// <summary>
    /// Draws one value of a drawer's type with the kit in the property row the inspector opened for it (its values slot
    /// is the layout host while the row lives, property_row::line gives its value lines). 'value' holds the value as
    /// reflection JSON; the callback edits it in place and returns true when it changed (a commit, or each frame of a
    /// drag), and the inspector writes it back through component.set. Each write is an undo step of its own, but for
    /// those of one drag: the kit's fields report theirs, and a drawer that writes in several frames of a drag of its
    /// own calls kit::report_drag (kit/widget.h) in each of them. A text field writes on 'committed', never on
    /// 'changed'. Main thread, inside an ImGui frame.
    /// </summary>
    using kit_drawer_draw_fn = bool (*)(kit::property_row *row, core::json::document *value, void *userData);

    /// <summary>
    /// A property drawer for the values of one reflected type, named as core::reflect::type_info names it. One module
    /// at a time may draw a type.
    /// </summary>
    struct kit_drawer_desc {
        static constexpr core::string_id EXTENSION_POINT{"editor.kit_drawer"};

        const char *typeName = nullptr;
        kit_drawer_draw_fn draw = nullptr;
        void *userData = nullptr;
    };

    static_assert(std::is_trivially_copyable_v<kit_drawer_desc>, "kit_drawer_desc crosses the module ABI");
}
