#pragma once

#include "editor/core/overlay_shapes.h"

#include "conjure/core/math.h"
#include "conjure/core/types.h"
#include "conjure/core/uuid.h"
#include "conjure/ecs/component.h"
#include "conjure/ecs/entity.h"

#include <optional>

// What a light reaches and a camera sees, as world-space lines around the object's icon in the Scene view: a light's
// direction, sphere, or cones, and a camera's view. They go to an overlay_line_sink as the Bounds and Physics overlays
// do, never to the renderer's debug draw, so no game view shows them. Private to the editor's libraries. Main thread.

namespace conjure::ecs {
    class world;
}

namespace conjure::editor {

    /// <summary>
    /// What an object_shape draws.
    /// </summary>
    enum class object_shape_kind : u8 {
        DIRECTION = 0,      // a directional light: an arrow of one size on the screen, as the light has no place
        SPHERE,             // a point light: its range
        CONE,               // a spot light: its inner and outer cone, as far as its range
        FRUSTUM,            // a perspective camera's view: its far end is curved, as Far is a distance
        BOX                 // an orthographic camera's view
    };

    /// <summary>
    /// A light or a camera as the last collection of the Scene view found it, posed in the world.
    /// </summary>
    struct object_shape {
        core::uuid guid = {};
        object_shape_kind kind = object_shape_kind::DIRECTION;
        bool active = true;
        math::vec3 position = math::vec3(0.0f);
        // Where the light shines or the camera looks, and the camera's up: unit vectors, across from one another.
        math::vec3 forward = math::vec3(0.0f, 0.0f, -1.0f);
        math::vec3 up = math::vec3(0.0f, 1.0f, 0.0f);
        std::optional<math::vec3> tint = {};                    // a light's colour, linear
        f32 range = 0.0f;                                       // SPHERE, CONE
        f32 innerRange = 0.0f;                                  // SPHERE
        f32 innerRadians = 0.0f;                                // CONE: from the axis to the edge
        f32 outerRadians = 0.0f;
        f32 nearPlane = 0.0f;                                   // FRUSTUM, BOX
        f32 farPlane = 0.0f;
        f32 height = 0.0f;                                      // BOX: the whole view's; FRUSTUM: at a metre away
    };

    /// <summary>
    /// How far past its near plane the view of a camera that is not selected is drawn, and where its edges begin to
    /// fade, in metres.
    /// </summary>
    inline constexpr f32 CAMERA_EDGE_LENGTH = 1.5f;
    inline constexpr f32 CAMERA_EDGE_SOLID = 1.0f;

    /// <summary>
    /// True for a shape the Scene view shows only while its object is selected: a point light's sphere, which would
    /// lie over everything the light reaches.
    /// </summary>
    [[nodiscard]] constexpr bool shows_only_selected(object_shape_kind kind) noexcept {
        return kind == object_shape_kind::SPHERE;
    }

    /// <summary>
    /// How much of its cones' edges a spot light that is not selected shows, and where they begin to fade, in metres.
    /// </summary>
    inline constexpr f32 LIGHT_EDGE_LENGTH = 1.0f;
    inline constexpr f32 LIGHT_EDGE_SOLID = 0.5f;

    /// <summary>
    /// How long the arrow of a directional light is, in pixels at 100 %.
    /// </summary>
    inline constexpr f32 LIGHT_ARROW_LENGTH = 72.0f;

    // The sun rotates with its parents, even when their scale is negative or zero.
    struct skylight_pose {
        ecs::entity parent = ecs::NULL_ENTITY;
        math::quat parentRotation = math::quat(1.0f, 0.0f, 0.0f, 0.0f);
        math::quat local = math::quat(1.0f, 0.0f, 0.0f, 0.0f);
    };

    [[nodiscard]] std::optional<skylight_pose> sun_pose(const ecs::world &world, ecs::entity entity);

    /// <summary>
    /// The shape of the light or the camera 'entity' carries, a light before a camera, as its icon; nullopt for an
    /// entity without either, and for one whose values draw nothing (no range, a far plane before the near one).
    /// </summary>
    [[nodiscard]] std::optional<object_shape> object_shape_of(
      const ecs::world &world,
      ecs::entity entity,
      const ecs::component_mask &mask,
      const pick_components &ids,
      const math::mat4 &pose
    );

    /// <summary>
    /// The primary light's local axes in world space. Its shape and handles use the same frame.
    /// </summary>
    [[nodiscard]] math::mat3 shape_axes(const object_shape &shape, const math::mat4 &pose) noexcept;

    /// <summary>
    /// Hands the shape's lines to the sink as overlay_mark::OBJECT and inner limits as OBJECT_INNER. A
    /// camera's view has the width 'aspect' gives its height. A 'selected' camera's view and spot light's cones are
    /// drawn whole, another's only as far as CAMERA_EDGE_LENGTH and LIGHT_EDGE_LENGTH, where their edges have faded
    /// out; one no longer than that is drawn whole too. False when the sink refused a line.
    /// </summary>
    [[nodiscard]] bool emit_object_shape(
      const object_shape &shape,
      f32 aspect,
      bool selected,
      overlay_line_sink &sink,
      const math::mat3 *axes = nullptr
    );
}
