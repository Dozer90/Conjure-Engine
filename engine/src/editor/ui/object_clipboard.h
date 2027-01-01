#pragma once

#include "editor/core/object_commands.h"

namespace conjure::editor::ui::object_clipboard {
    [[nodiscard]] bool available(editor_context &context);
    [[nodiscard]] std::string_view notice(editor_context &context);
    [[nodiscard]] bool copy(editor_context &context, core::uuid target, bool cut);
    [[nodiscard]] bool paste(editor_context &context, objects::placement where = {}, bool keepDepth = false);
}
