#pragma once

#include "conjure/core/api.h"

// What the windowed editor UI does for core commands (docs/design/04_editor.md 3.14, 3.15). editor_core cannot
// include the UI, so the UI layer implements this interface and registers it on the editor_context while it is
// attached (editor_context::set_ui_host); commands that need the UI answer NOT_AVAILABLE while none is registered.
// Requests take effect at the next safe point (layout before the dockspace is
// submitted, fonts and metrics outside the ImGui frame). Main thread only.

namespace conjure::editor {

    /// <summary>
    /// The UI side of the editor, registered on the editor_context by the attached UI layer.
    /// </summary>
    class CONJURE_API editor_ui_host {
        public:
            editor_ui_host();
            virtual ~editor_ui_host();

            editor_ui_host(const editor_ui_host &) = delete;
            editor_ui_host &operator=(const editor_ui_host &) = delete;

        public:
            /// <summary>
            /// Schedules the default workspace layout to be rebuilt before the next dockspace is drawn; the saved
            /// layout of the project is replaced by it.
            /// </summary>
            virtual void request_layout_reset() = 0;

            /// <summary>
            /// Tells the UI that the active theme or its contents changed; the UI reads the active theme from the
            /// editor_context and applies it at its next safe point.
            /// </summary>
            virtual void request_theme_refresh() = 0;

            /// <summary>
            /// True during a number drag whose hidden pointer the game must leave to the editor.
            /// </summary>
            [[nodiscard]] virtual bool number_captured() const noexcept {
                return false;
            }
    };
}
