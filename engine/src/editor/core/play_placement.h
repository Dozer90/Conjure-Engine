#pragma once

#include "editor/core/view_placement.h"

#include <string>

namespace conjure::editor::play_placement {

    enum class target_kind : u8 { CAMERA, CHARACTER, RIGID_BODY };

    struct target {
        ecs::entity entity = {};
        target_kind kind = target_kind::CAMERA;

        [[nodiscard]] bool operator==(const target &) const = default;
    };

    struct placement {
        target subject = {};
        view_placement::camera_pose pose = {};   // a player uses only the local transform
    };

    // Choosing the object for the menu never opens a physics query.
    [[nodiscard]] core::result<target> choose(editor_context &context);
    [[nodiscard]] std::string name_of(editor_context &context, target subject);

    // Resolve on the live Edit scene, then apply once to the snapshotted scene before any game callback.
    [[nodiscard]] core::result<placement> prepare(editor_context &context);
    [[nodiscard]] core::result<void> apply(editor_context &context, const placement &start);
}
