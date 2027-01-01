#pragma once

#include "editor/core/object_text.h"

#include "conjure/core/math/transform.h"

#include <optional>
#include <span>

namespace conjure::editor {
    class command_registry;
    class editor_context;

    namespace support {
        // Resolve only by project identity, including prefab files not yet resident in the open scene.
        [[nodiscard]] core::status prepare_pasted_prefabs(
          editor_context &context,
          const scene::prefab_file &addition,
          scene::scene_text &kept
        );
    }

    namespace objects {
        struct placement {
            std::optional<core::uuid> parent = {};
            std::optional<math::vec3> position = {};
        };

        struct insertion {
            std::vector<core::uuid> roots = {};
            std::vector<std::string> warnings = {};
            std::vector<core::uuid> assets = {};
        };

        [[nodiscard]] bool available(editor_context &context);
        [[nodiscard]] core::result<group> capture(editor_context &context, std::span<const ecs::entity> entities);
        [[nodiscard]] core::result<insertion> insert(
          editor_context &context,
          group &objects,
          const placement &where,
          scene::prefab_file_snapshot &destination
        );
        // An empty local preserves the exact saved fields, including a signed scale.
        [[nodiscard]] std::optional<math::transform> local_at(
          const root_pose &pose, const math::vec3 &offset, const math::mat4 &above, bool &approximate
        );
        void register_commands(command_registry &registry);
    }
}
