#pragma once

#include "editor/core/prefab_view.h"

#include "conjure/editor/protocol/protocol_message.h"

#include "conjure/core/json/document.h"
#include "conjure/core/types.h"
#include "conjure/core/uuid.h"

#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace conjure::editor {

    // The Entity menu, Add Component and Assets drops share one attachment transaction.
    // Only the new shortcuts require a live source and the same selection in Edit mode.
    struct script_attachment {
        struct object {
            core::uuid guid = {};
            u64 entity = 0;
            std::string name = {};
        };

        std::vector<object> targets = {};
        std::vector<std::string> classes = {};
        core::json::document listing = {};
        scene_moment moment = {};
        prefab_address document = {};
        bool editing = false;
        bool shortcut = false;
        std::vector<core::uuid> selection = {};
        core::uuid file = {};
        std::string path = {};
        u64 inputs = 0;
        std::optional<protocol_response> failure = {};
        std::string problem = {};

        void prepare(editor_context &context, core::uuid hit = {});
        [[nodiscard]] bool current(editor_context &context) const;
        [[nodiscard]] std::string duplicate(editor_context &context, std::string_view name) const;
        [[nodiscard]] bool attach(editor_context &context, const std::string &name, bool recheck);
    };
}

namespace conjure::editor::ui {
    void remember_script_drag(editor_context &context, core::uuid file);
    [[nodiscard]] bool dragging_script(editor_context &context, core::uuid file);
    void drop_script(editor_context &context, core::uuid file, core::uuid hit);
}
