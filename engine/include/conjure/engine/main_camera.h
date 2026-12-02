#pragma once

#include "conjure/core/api.h"
#include "conjure/core/types.h"
#include "conjure/ecs/entity.h"

// The main-camera rule (docs/design/02_renderer.md, 06_engine_loop.md): which camera the game view shows. The
// renderer's extraction keeps its own loop because it needs every camera, not only the first; the two agree on
// which camera comes first. The C# camera_main entry and the editor's game camera (editor/core/scene_view.h
// game_camera: the Game panel, the Scene panel's camera frame and view.screenshot camera "game") choose through it.

namespace conjure::ecs {
    class world;
}

namespace conjure::engine {

    /// <summary>
    /// The camera extraction shows first: among the enabled entities (neither scene.disabled nor scene.inactive)
    /// holding renderer::camera_component and scene::render_world_transform, a main camera (isMain) before any
    /// other, then the highest priority, then the first in world order (archetype creation order, then row).
    /// NULL_ENTITY when there is none, when the world has never registered those components, and always in a
    /// build without the renderer. Reads the world without changing it; the caller keeps it from changing
    /// structurally meanwhile (main thread, outside a world flush).
    /// </summary>
    [[nodiscard]] CONJURE_API ecs::entity find_main_camera(const ecs::world &world);

    /// <summary>
    /// The same choice as find_main_camera(world), with 'examined' set to the candidate entities it visited: the rows
    /// of the archetypes holding renderer::camera_component and scene::render_world_transform and neither
    /// scene.disabled nor scene.inactive, so the cost follows the cameras and not the size of the world. 'examined' is
    /// 0 when there is no candidate, when the world has never registered those components, and always in a build
    /// without the renderer. Allocates nothing, except that a first call may intern a component name no one has
    /// interned yet (an unregistered scene tag's); the same threading rule as find_main_camera(world).
    /// </summary>
    [[nodiscard]] CONJURE_API ecs::entity find_main_camera(const ecs::world &world, u32 &examined);
}
