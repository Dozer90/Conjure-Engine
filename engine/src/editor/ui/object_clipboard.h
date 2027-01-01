#pragma once

#include "editor/core/object_commands.h"

namespace conjure::editor::ui::object_clipboard {
    [[nodiscard]] bool available(editor_context &context);
    [[nodiscard]] std::string_view notice(editor_context &context);
    [[nodiscard]] bool can_cut(editor_context &context, core::uuid target = {});
    [[nodiscard]] bool copy(editor_context &context, core::uuid target, bool cut);
    [[nodiscard]] bool paste(
      editor_context &context, objects::placement where = {}, bool keepDepth = false, u64 expected = 0
    );

    // Read on opening and on activation only. The panel supplies a destination only when Paste was chosen.
    [[nodiscard]] u64 menu_clipboard(editor_context &context);
    [[nodiscard]] bool draw_menu(editor_context &context, u64 clipboard, core::uuid target = {});
    [[nodiscard]] bool shortcuts(editor_context &context, bool focused);
}
