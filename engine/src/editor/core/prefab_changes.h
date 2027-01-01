#pragma once

#include "conjure/core/json/document.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"
#include "conjure/ecs/entity.h"
#include "conjure/scene/prefab_nested.h"

#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace conjure::ecs {
    class component_registry;
}

namespace conjure::editor {
    class editor_context;

    namespace changes {
        // The key identifies the part and field, never a row index. List entries with no stable
        // identity belong to one field. "before" is the joined value that Revert would reveal.
        using swatch = std::optional<std::array<u8, 4>>;
        struct line {
            scene::copy_change target = {};
            std::string key = {};
            std::string part = {};
            std::string label = {};
            std::string component = {};
            std::string_view icon = "entity.group";     // a registered icon: the object's, or a script's
            std::string before = {};
            std::string after = {};
            std::string hint = {};
            std::string beforeHint = {};
            std::string afterHint = {};
            std::string beforeWhole = {};       // a property's value without rounding, shown on hover
            std::string afterWhole = {};
            swatch beforeColour = {};
            swatch afterColour = {};
            core::json::document prefabValue = {};
            core::json::document copyValue = {};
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
            bool writable = true;
            [[nodiscard]] bool may_apply(const line &row) const noexcept;
            [[nodiscard]] bool may_apply_all() const;
            u32 count = 0;
            std::vector<line> rows = {};

            [[nodiscard]] std::string_view apply_hint() const noexcept;
            [[nodiscard]] core::json::document describe() const;
        };

        [[nodiscard]] core::status check_source(editor_context &context, const assets::asset_id &id);
        [[nodiscard]] comparison lines_of(
          const scene::copy_comparison &copy, const ecs::component_registry &registry, editor_context *context = nullptr
        );
        [[nodiscard]] core::result<comparison> inspect(editor_context &context, ecs::entity root);
    }
}
