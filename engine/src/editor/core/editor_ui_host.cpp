#include "conjure/editor/editor_ui_host.h"

// The out-of-line special members of the UI interface (docs/CONVENTIONS.md 3: constructors and destructors live in
// the .cpp), so its vtable is emitted once, in conjure_editor_core.

namespace conjure::editor {

    editor_ui_host::editor_ui_host() = default;
    editor_ui_host::~editor_ui_host() = default;
}
