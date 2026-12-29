#pragma once

#include "conjure/core/math.h"
#include "conjure/core/result.h"
#include "conjure/ecs/entity.h"

#include <optional>

namespace conjure::scene {
    class scene;
}

namespace conjure::editor {
    class editor_context;
}

namespace conjure::editor::view_placement {

    struct camera_pose {
        math::transform local = {};
        bool orthographic = false;
        f32 lens = 0.0f;     // vertical radians in perspective, height in orthographic
        bool unchanged = false;
    };

    [[nodiscard]] std::optional<math::mat4> world_matrix(const scene::scene &scene, ecs::entity entity);
    [[nodiscard]] bool has_camera(editor_context &context, ecs::entity target);
    [[nodiscard]] ecs::entity alignment_target(editor_context &context);

    // Compute first without touching the scene. A camera with an unrepresentable view stays where it is.
    [[nodiscard]] core::result<camera_pose> camera_from_view(editor_context &context, ecs::entity target);
}
