#pragma once

#include "conjure/core/math/glm_types.h"
#include "conjure/scene/prefab_nested.h"

#include <string>
#include <string_view>
#include <vector>

namespace conjure::editor::objects {
    inline constexpr usize MAX_TEXT = 64 * MIB;
    inline constexpr std::string_view MARKER = "conjure.objects";

    struct root_pose {
        core::uuid id = {};
        core::uuid parent = {};
        math::mat4 world{1.0f};
        math::mat4 above{1.0f};
    };

    // Names of the source and the original parents are hints only. The copy id is never authority to move.
    struct group {
        core::uuid source = {};
        core::uuid copy = {};
        bool cut = false;
        std::vector<root_pose> roots = {};
        scene::prefab_file file = {};
    };

    [[nodiscard]] core::result<core::json::document> write(const group &objects);
    [[nodiscard]] core::result<group> read(const core::json::value &packet, const ecs::component_registry &registry);
    [[nodiscard]] core::result<group> parse(std::string_view text, const ecs::component_registry &registry);
}
