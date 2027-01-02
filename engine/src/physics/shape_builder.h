#pragma once

#include "physics/jolt_include.h"
#include "physics/shape_cache.h"

#include "conjure/physics/components.h"

#include "conjure/core/math/glm_types.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"
#include "conjure/core/uuid.h"
#include "conjure/ecs/entity.h"

#include <Jolt/Core/Reference.h>
#include <Jolt/Physics/Collision/Shape/Shape.h>
#include <Jolt/Physics/Collision/Shape/SubShapeID.h>

#include <vector>

// Collider components to one Jolt shape (docs/design/14_physics.md 3.3): leaves in a fixed order (box,
// sphere, capsule, convex, mesh), a single leaf at the entity origin stays the leaf, anything else
// becomes a StaticCompoundShape; leaves are shared through the shape_cache, the world scale wraps the
// result in a ScaledShape. Every collider problem degrades with a WARN (the body is built without the
// offending collider). A convex or mesh collider whose asset is not loaded sets pendingAsset instead: nothing
// is built or logged until the asset is there (14_physics.md 3.3, unloaded asset_refs keep the body pending).

namespace conjure::physics {

    /// <summary>
    /// The colliders of one entity (null when absent) and the context the build needs.
    /// </summary>
    struct shape_build_input {
        const ecs::world *world = nullptr;      // names the entity in messages
        ecs::entity entity = {};
        motion_type motion = motion_type::STATIC;
        math::vec3 scale = math::vec3(1.0f);
        const box_collider *box = nullptr;
        const sphere_collider *sphere = nullptr;
        const capsule_collider *capsule = nullptr;
        const convex_collider *convex = nullptr;
        const mesh_collider *mesh = nullptr;
        bool queryOnly = false;
    };

    enum class leaf_kind : u8 {
        BOX = 1,
        SPHERE,
        CAPSULE,
        CONVEX,
        MESH
    };

    // Only an opted-in leaf has a surface. Its prefix stops before any mesh triangle bits.
    struct one_way_surface {
        ecs::entity part = {};
        math::vec3 normal = math::vec3(0.0f);
        math::vec3 point = math::vec3(0.0f);    // the highest one along the normal, in body space (not of a mesh)
        // Where the collider lies in the body, so that the filter can tell how an edit moved it.
        math::vec3 position = math::vec3(0.0f);
        math::quat rotation = math::quat(1.0f, 0.0f, 0.0f, 0.0f);
        leaf_kind kind = leaf_kind::BOX;
        one_way_face side = one_way_face::OFF;
        u32 mask = 0;
        u32 prefix = 0;

        void prepend(const JPH::SubShapeIDCreator &path) noexcept {
            const u32 bits = path.GetNumBitsWritten();
            const u32 low = (1u << bits) - 1u;
            prefix = (prefix << bits) | (path.GetID().GetValue() & low);
            mask = (mask << bits) | low;
        }
    };

    /// <summary>
    /// What build_shape produced.
    /// </summary>
    struct shape_build_result {
        JPH::RefConst<JPH::Shape> shape = {};     // null when no collider could be built
        bool hasCollider = false;                 // at least one collider component is present
        // A convex / mesh collider that would be built references an asset that is not loaded: the shape is
        // null and nothing else was built or logged.
        bool pendingAsset = false;
        // Jolt refused a shape or compound. The simulation warns about the cause. Otherwise a null
        // shape means no collider has anything to build, e.g. a null asset id or a dynamic mesh collider.
        bool refused = false;
        bool isTrigger = false;
        u64 leafKey = 0;                          // cache key of a single shared leaf, else 0
        core::uuid convexAsset = {};
        core::uuid meshAsset = {};
        std::vector<one_way_surface> surfaces = {};
    };

    /// <summary>
    /// Builds the shape for the colliders. The result's shape is null when nothing could be built
    /// (no collider, no collider with something to build, every such collider refused by Jolt, or an asset
    /// is pending, which is checked before anything is built).
    /// </summary>
    [[nodiscard]] shape_build_result build_shape(const shape_build_input &input, shape_cache &cache);

    /// <summary>
    /// A value that changes when the authored colliders change: which collider kinds the entity has and every
    /// field of each (the asset of a convex or mesh collider by its id). Motion type and scale are not part
    /// of it. Hashed from the fields' bits, never from the structs' bytes, so padding cannot differ between
    /// two equal colliders, and a NaN field compares equal to itself. The world keeps the signature a body's
    /// shape was built from and compares it when a collider column was stamped (code sweep F058): change
    /// detection is per chunk, so a stamp alone does not say which row was edited.
    /// </summary>
    [[nodiscard]] u64 collider_signature(const shape_build_input &input) noexcept;
}
