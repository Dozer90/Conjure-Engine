#pragma once

#include "conjure/core/uuid.h"

#include <map>
#include <string>
#include <string_view>
#include <utility>

namespace conjure::editor {
    class editor_context;
    struct persist_capture;
    struct persist_report;

    // The Inspector's last unticked clip. A preference, never a fifth animation field.
    struct sprite_choices {
        using changes = std::map<std::pair<core::uuid, std::string>, std::string>;

        [[nodiscard]] static std::string key(editor_context &context, core::uuid object, core::uuid picture);
        [[nodiscard]] static std::string_view last(editor_context &context, core::uuid object, const std::string &key);
        static void remember(editor_context &context, const changes &edits);
        static void finish(editor_context &context, const persist_capture &capture, const persist_report &report);
    };
}
