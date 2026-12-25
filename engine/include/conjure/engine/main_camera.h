#pragma once

#include "conjure/core/api.h"
#include "conjure/core/types.h"
#include "conjure/ecs/entity.h"

// Runtime extraction, the C# camera_main entry and the editor's game camera all use this choice. The editor
// shows it in the Game panel, the Scene panel's camera frame and view.screenshot with camera "game".

namespace conjure::ecs {
    class world;
}

namespace conjure::engine {

    /// <summary>
    /// The camera the game shows. Among the enabled entities (neither scene.disabled nor scene.inactive)
    /// holding a renderer::camera_component that is on and scene::render_world_transform, a main camera (isMain)
    /// before any other, then the highest priority, then the first in world order (archetype creation order, then row).
    /// NULL_ENTITY when there is none, when the world has never registered those components, and always in a
    /// build without the renderer. Reads the world without changing it; the caller keeps it from changing
    /// structurally meanwhile (main thread, outside a world flush).
    /// </summary>
    [[nodiscard]] CONJURE_API ecs::entity find_main_camera(const ecs::world &world);

    /// <summary>
    /// The same choice as find_main_camera(world), with 'examined' set to the candidate entities it visited: the rows
    /// of the archetypes holding renderer::camera_component switched on and scene::render_world_transform and neither
    /// scene.disabled nor scene.inactive, so the cost follows the cameras and not the size of the world. 'examined' is
    /// 0 when there is no candidate, when the world has never registered those components, and always in a build
    /// without the renderer. Allocates nothing, except that a first call may intern a component name no one has
    /// interned yet (an unregistered scene tag's); the same threading rule as find_main_camera(world).
    /// </summary>
    [[nodiscard]] CONJURE_API ecs::entity find_main_camera(const ecs::world &world, u32 &examined);
}
