#pragma once

#include "conjure/core/math.h"
#include "conjure/core/types.h"
#include "conjure/core/uuid.h"

#include <optional>

namespace conjure::editor {
    class editor_context;
}

namespace conjure::editor::ui {

    /// <summary>
    /// What a dropped material goes on: the part under the pointer in the Scene view, every part from a Hierarchy row.
    /// </summary>
    struct material_target {
        core::uuid object = {};
        std::optional<u32> slot = {};       // nullopt for every slot the object's model uses
    };

    /// <summary>
    /// Whether the asset is a material. It goes onto an object: nothing of its own is placed in the scene.
    /// </summary>
    [[nodiscard]] bool is_material(editor_context &context, const core::uuid &asset);

    /// <summary>
    /// The surface at 'uv' (0..1) of the Scene view's picture, a null object over empty space. Icons and the boxes of
    /// objects without a picture are looked through: they have no surface.
    /// </summary>
    [[nodiscard]] material_target material_target_at(editor_context &context, const math::vec2 &uv, f32 aspect);

    /// <summary>
    /// Whether the object has a slot for a material: a Mesh Renderer, a Line, or a Trail.
    /// </summary>
    [[nodiscard]] bool takes_material(editor_context &context, const core::uuid &object);

    /// <summary>
    /// Gives the material to the target in one undo step. A target that is selected stands for the whole selection, as
    /// an edit of the same slot in the Inspector does: an object without that slot is left as it is.
    /// </summary>
    void drop_material(editor_context &context, const core::uuid &material, const material_target &target);
}
