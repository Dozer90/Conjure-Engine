#pragma once

#include "conjure/core/api.h"
#include "conjure/core/json/document.h"
#include "conjure/core/math.h"
#include "conjure/core/types.h"
#include "conjure/core/uuid.h"
#include "conjure/ecs/component.h"
#include "conjure/ecs/entity.h"
#include "conjure/scene/scene.h"

#include <optional>
#include <span>
#include <string_view>
#include <vector>

// CPU picking (docs/design/04_editor.md D10, 3.8): a slab test over every candidate's world bounds sorted by
// entry distance, then, for mode MESH, the triangles of the mesh asset's CPU geometry (sprites test their
// quad) until a hit is closer than the next candidate's entry distance. Ties between bounds-only hits go to
// the smaller volume so a child inside its parent stays selectable. Mode PHYSICS delegates to Jolt.

namespace conjure::core::jobs {
    class job_system;
}

namespace conjure::physics {
    class physics_world;
}

namespace conjure::editor {

    enum class pick_mode : u8 {
        MESH = 0,
        BOUNDS,
        PHYSICS
    };

    /// <summary>
    /// The wire name of a mode ("mesh").
    /// </summary>
    [[nodiscard]] CONJURE_API std::string_view to_string(pick_mode mode) noexcept;

    /// <summary>
    /// Parses a wire name; nullopt for anything else.
    /// </summary>
    [[nodiscard]] CONJURE_API std::optional<pick_mode> parse_pick_mode(std::string_view text) noexcept;

    struct pick_candidate {
        core::uuid guid = {};
        math::aabb worldBounds = {};
        ecs::entity entity = {};
    };

    struct CONJURE_API pick_result {
        core::uuid guid = {};
        math::vec3 point = math::vec3(0.0f);
        math::vec3 normal = math::vec3(0.0f, 1.0f, 0.0f);
        f32 distance = 0.0f;
        bool hit = false;
        std::optional<u32> materialSlot = {};       // of the mesh part hit; none where no triangle was tested

        /// <summary>
        /// {hit, guid, point, normal, distance} as view.pick returns it.
        /// </summary>
        [[nodiscard]] core::json::document to_json() const;
    };

    /// <summary>
    /// What the narrow phase needs: the scene (components and transforms) and, for mode PHYSICS, the physics
    /// world. Jobs parallelise the broad phase above 4096 candidates when given.
    /// </summary>
    struct pick_context {
        const scene::scene *scene = nullptr;
        const physics::physics_world *physics = nullptr;
        core::jobs::job_system *jobs = nullptr;
        f32 maxDistance = 1.0e6f;       // bounds both the bounds entry and the narrow-phase (triangle) hit
    };

    /// <summary>
    /// Every active entity (scene::is_active: it and every ancestor enabled) with renderable or framing bounds:
    /// mesh renderers and world sprites use their world bounds, lights and cameras a fixed 0.5 m box around
    /// their position. Screen sprites are picked in pixels separately. Entities without a transform are skipped.
    /// </summary>
    [[nodiscard]] CONJURE_API std::vector<pick_candidate> gather_pick_candidates(const scene::scene &scene);

    /// <summary>
    /// The box for an entity's outline and framing. Includes sprite bounds irrespective of space. nullopt
    /// for an inactive entity, one without a world transform, or one with nothing drawn or framed.
    /// </summary>
    [[nodiscard]] CONJURE_API std::optional<math::aabb> pick_bounds(const scene::scene &scene, ecs::entity entity);

    /// <summary>
    /// Ids of the mesh, sprite, camera, light, Skylight and particle emitter that make an entity pickable.
    /// Each id is invalid if its module is unavailable.
    /// </summary>
    struct pick_components {
        ecs::component_id mesh = {};
        ecs::component_id sprite = {};
        ecs::component_id camera = {};
        ecs::component_id light = {};
        ecs::component_id emitter = {};
        ecs::component_id skylight = {};
    };

    /// <summary>
    /// The scene's pick_components, looked up in its registry (one lookup each, each under the registry's lock):
    /// looked up once for many pick_bounds calls.
    /// </summary>
    [[nodiscard]] CONJURE_API pick_components pick_component_ids(const scene::scene &scene);

    /// <summary>
    /// pick_bounds with the components already looked up (pick_component_ids of the same scene): what a caller that
    /// asks for many entities in one frame uses (the Scene view's selection outline).
    /// </summary>
    [[nodiscard]] CONJURE_API std::optional<math::aabb> pick_bounds(
      const scene::scene &scene,
      const pick_components &components,
      ecs::entity entity
    );

    /// <summary>
    /// What pick_bounds is the world box around: the entity's own bounds in its own space, and the matrix that places
    /// them, so they turn with it. The fixed box of a camera or a light is not turned: it is in the world as it is.
    /// </summary>
    struct pick_box {
        math::aabb local = {};
        math::mat4 worldFromLocal = math::mat4(1.0f);
        math::vec3 origin = math::vec3(0.0f);       // the entity's position in the world
        bool drawn = true;                          // false for a camera or a light alone, which has no picture
        bool sprite = false;                        // a sprite's flat quad, not a mesh's box
    };

    /// <summary>
    /// An entity's pick_box; nullopt where pick_bounds gives none.
    /// </summary>
    [[nodiscard]] CONJURE_API std::optional<pick_box> find_pick_box(
      const scene::scene &scene,
      const pick_components &components,
      ecs::entity entity
    );

    /// <summary>
    /// Picks among the candidates (see the header comment). With mode PHYSICS the candidates are ignored and
    /// context.physics is queried (a miss when it is null).
    /// </summary>
    [[nodiscard]] CONJURE_API pick_result pick(
      const math::ray &ray,
      std::span<const pick_candidate> candidates,
      pick_mode mode,
      const pick_context &context = {}
    );
}
