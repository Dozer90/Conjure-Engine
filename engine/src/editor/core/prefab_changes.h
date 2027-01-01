#pragma once

#include "conjure/core/json/document.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"
#include "conjure/ecs/entity.h"
#include "conjure/scene/prefab_nested.h"

#include <string>
#include <vector>

namespace conjure::ecs {
    class component_registry;
}

namespace conjure::editor {
    class editor_context;

    namespace changes {
        // The key identifies the part and field, never a row index. List entries with no stable
        // identity belong to one field. "before" is the joined value that Revert would reveal.
        struct line {
            std::string key = {};
            std::string part = {};
            std::string label = {};
            std::string component = {};
            std::string before = {};
            std::string after = {};
            std::string hint = {};
            u32 oldPosition = 0;
            u32 newPosition = 0;
            bool placement = false;
            bool local = false;
            bool unavailable = false;
            bool list = false;
            bool script = false;
        };

        struct comparison {
            std::string source = {};
            std::string file = {};
            std::string guid = {};
            bool nested = false;
            u32 count = 0;
            std::vector<line> rows = {};

            [[nodiscard]] core::json::document describe() const;
        };

        [[nodiscard]] comparison lines_of(const scene::copy_comparison &copy, const ecs::component_registry &registry);
        [[nodiscard]] core::result<comparison> inspect(editor_context &context, ecs::entity root);
    }
}
