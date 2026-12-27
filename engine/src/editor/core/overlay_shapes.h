#pragma once

#include "conjure/editor/picker.h"

#include "conjure/core/math.h"
#include "conjure/core/types.h"

#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
    #include "conjure/assets/asset_ref.h"
    #include "conjure/assets/asset_types.h"
    #include "conjure/physics/collision_mesh_asset.h"
#endif

#include <optional>
#include <span>
#include <vector>

// The Scene view's editor-only overlays in world space (docs/design/04b_editor_widget_kit.md 3.16.12; code sweep F519):
// every entity's bounds and every body's collision shape as world-space lines, which the Scene view projects and paints
// over its picture with the kit (editor/ui/scene_overlays.h, viewport_panel.cpp). They are the editor's marks, never
// the game's: nothing here goes through the renderer's debug draw, which every camera view draws, so neither the Game
// view, a screenshot nor an exported game shows them. The walks read the world's archetypes directly (no query object,
// nothing allocated but a convex hull the first frame it shows), look at MAX_OVERLAY_ENTITIES entities a walk at most
// and hand over only the shapes whose world bounds the sink's view may show, so a frame of a huge scene costs a
// bounded time and the entities out of view spend none of the sink's budget. A walk that could not hand over all it
// should says so (overlay_walk::complete), and the Scene view shows that its overlay is partial. Private to the
// editor's libraries. Main thread.

namespace conjure::physics {
    class physics_world;
}

namespace conjure::scene {
    class scene;
}

namespace conjure::editor {

    class selection_set;

    /// <summary>
    /// What a line of the overlays belongs to: an entity's bounds, a selected entity's bounds, a body's collision shape
    /// or a trigger body's (the Scene view draws each in its own look), or what a light reaches and a camera sees
    /// (object_shapes.h), a spot light's inner cone apart.
    /// </summary>
    enum class overlay_mark : u8 {
        BOUNDS = 0,
        SELECTED_BOUNDS,
        COLLIDER,
        TRIGGER,
        JOINT,
        MISSING_JOINT,
        OBJECT,
        OBJECT_INNER
    };

    /// <summary>
    /// The most entities one walk looks at in a frame, those out of the view included (each costs its world bounds and
    /// a test against the view): the entities past it get no overlay and the walk is not complete, so a scene of a
    /// hundred thousand entities costs the frame a bounded time.
    /// </summary>
    inline constexpr u32 MAX_OVERLAY_ENTITIES = 16384;

    /// <summary>
    /// The straight segments a circle of a sphere or a capsule is drawn with.
    /// </summary>
    inline constexpr u32 OVERLAY_CIRCLE_SEGMENTS = 32;

    /// <summary>
    /// The most convex hulls a convex_hull_cache keeps: past them the one drawn longest ago gives way, never one the
    /// frame has drawn already.
    /// </summary>
    inline constexpr usize MAX_CACHED_HULLS = 256;

    /// <summary>
    /// The most convex hulls a convex_hull_cache builds in one frame: a scene of many convex colliders shows its
    /// hulls over a few frames, never one long frame.
    /// </summary>
    inline constexpr u32 MAX_HULL_BUILDS_PER_FRAME = 4;

    /// <summary>
    /// Receives the overlays' world-space lines, and says which world boxes its view may show.
    /// </summary>
    class overlay_line_sink {
        public:
            overlay_line_sink();
            virtual ~overlay_line_sink();

            overlay_line_sink(const overlay_line_sink &) = delete;
            overlay_line_sink &operator=(const overlay_line_sink &) = delete;

        public:
            /// <summary>
            /// One world-space line of a mark. False when the sink takes no more lines (its frame's budget is spent),
            /// which ends the walk. The lines of an outline that run on from one another (a circle's segments) come one
            /// after the other, each starting at the point the last one ended at.
            /// </summary>
            [[nodiscard]] virtual bool line(const math::vec3 &from, const math::vec3 &to, overlay_mark mark) = 0;

            /// <summary>
            /// A line that fades out on its way to 'to'. A sink that shows no fading takes it as a line.
            /// </summary>
            [[nodiscard]] virtual bool fading_line(const math::vec3 &from, const math::vec3 &to, overlay_mark mark);

            /// <summary>
            /// How many metres one pixel at 100 % covers at the point: for a mark of one size on the screen, and for
            /// how finely a circle is drawn. A centimetre for a sink without a picture.
            /// </summary>
            [[nodiscard]] virtual f32 pixel_size(const math::vec3 &point) const;

            /// <summary>
            /// False when nothing inside the world box can show in the sink's view: the walks hand over no line of a
            /// shape whose box it is. True may include a box that shows nothing (the test is conservative).
            /// </summary>
            [[nodiscard]] virtual bool sees(const math::aabb &bounds) const = 0;
    };

    /// <summary>
    /// What a walk did: the entities it looked at, the shapes it handed over whole (an entity's bounds, a body's
    /// collision shape), and whether it handed over all it should: false when it stopped at MAX_OVERLAY_ENTITIES, when
    /// the sink refused a line, or when a convex hull it would draw waits for a later frame or a place in the cache.
    /// </summary>
    struct overlay_walk {
        u32 visited = 0;
        u32 shapes = 0;
        bool complete = true;
    };

    /// <summary>
    /// The convex hulls the Physics overlay draws, each the hull the physics world collides with
    /// (physics::outline_convex_hull): one per collision mesh, its version and the collider's convex radius, built
    /// the first frame a collider shows it (at most MAX_HULL_BUILDS_PER_FRAME a frame) and kept, so a steady frame
    /// builds and allocates nothing. At most MAX_CACHED_HULLS: past them the one drawn longest ago gives way, never one
    /// drawn this frame, so a frame that shows more hulls than the cache holds draws the same ones every frame and
    /// builds nothing more (the rest wait, counted by waiting()). A mesh that makes no hull is kept as none: its
    /// collider draws nothing, as the physics world builds nothing for it. Empty in a build without physics. Main
    /// thread.
    /// </summary>
    class convex_hull_cache {
        private:
#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
            /// <summary>
            /// One mesh's hull at one version and radius; no outline where it makes none.
            /// </summary>
            struct entry {
                assets::asset_id mesh = {};
                u32 version = 0;
                f32 convexRadius = 0.0f;
                u64 lastUsed = 0;
                u64 lastFrame = 0;
                std::optional<physics::convex_hull_outline> outline = std::nullopt;
            };

            std::vector<entry> mEntries = {};
#endif
            u64 mUses = 0;                      // lookups so far: an entry's lastUsed orders the evictions
            u64 mFrame = 1;                     // frames begun: an entry drawn in the current one is never evicted
            u64 mBuilds = 0;                    // hulls built so far
            u32 mBuildsThisFrame = 0;
            u32 mWaiting = 0;                   // lookups since begin_frame that found no hull yet

        public:
            convex_hull_cache();
            ~convex_hull_cache();

            convex_hull_cache(const convex_hull_cache &) = delete;
            convex_hull_cache &operator=(const convex_hull_cache &) = delete;

            convex_hull_cache(convex_hull_cache &&) noexcept = default;
            convex_hull_cache &operator=(convex_hull_cache &&) noexcept = default;

        public:
            /// <summary>
            /// Starts a frame: it may build MAX_HULL_BUILDS_PER_FRAME hulls again, and none of its hulls is drawn yet.
            /// </summary>
            void begin_frame() noexcept;

#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
            /// <summary>
            /// The hull of a loaded mesh with a convex radius, built now when the cache has none, the frame's builds
            /// allow and a place is free or held by a hull the frame has not drawn; nullptr for a mesh not loaded, one
            /// that makes no hull, or one that waits (no build left this frame, or every place held by a hull drawn
            /// this frame), which waiting() counts. Valid until the next call.
            /// </summary>
            [[nodiscard]] const physics::convex_hull_outline *outline_of(
              const assets::asset_ref<physics::collision_mesh_asset> &mesh,
              f32 convexRadius
            );
#endif

            /// <summary>
            /// The hulls kept, those that make none included.
            /// </summary>
            [[nodiscard]] usize size() const noexcept;

            /// <summary>
            /// The hulls built since the cache was made.
            /// </summary>
            [[nodiscard]] u64 builds() const noexcept {
                return mBuilds;
            }

            /// <summary>
            /// The lookups since begin_frame that found no hull yet: no build was left, or every place held a hull
            /// drawn this frame. A later frame draws them, or none while a frame shows more than MAX_CACHED_HULLS.
            /// </summary>
            [[nodiscard]] u32 waiting() const noexcept {
                return mWaiting;
            }
    };

    /*-----------------------------------------------------------------------*/
    // Shapes: each hands its lines to the sink and returns false as soon as the sink refuses one.

    /// <summary>
    /// The twelve edges of the box from -halfExtents to halfExtents, placed by 'worldFromBox'.
    /// </summary>
    [[nodiscard]] bool emit_box(
      const math::mat4 &worldFromBox,
      const math::vec3 &halfExtents,
      overlay_mark mark,
      overlay_line_sink &sink
    );

    /// <summary>
    /// The twelve edges of a world box; nothing (true) for a box that is not valid.
    /// </summary>
    [[nodiscard]] bool emit_aabb(const math::aabb &bounds, overlay_mark mark, overlay_line_sink &sink);

    /// <summary>
    /// A sphere of 'radius' about the origin placed by 'worldFromSphere': its three great circles (in the XY, YZ and ZX
    /// planes), OVERLAY_CIRCLE_SEGMENTS segments each, each circle's segments running on from one another.
    /// </summary>
    [[nodiscard]] bool emit_sphere(
      const math::mat4 &worldFromSphere,
      f32 radius,
      overlay_mark mark,
      overlay_line_sink &sink
    );

    /// <summary>
    /// A capsule along its Y axis placed by 'worldFromCapsule' (physics::capsule_collider: two half spheres of 'radius'
    /// whose centres lie 'halfHeight' above and below the origin): the circles where each half sphere meets the
    /// cylinder, and its outline in the XY and ZY planes (two half circles joined by two lines each, one run around).
    /// </summary>
    [[nodiscard]] bool emit_capsule(
      const math::mat4 &worldFromCapsule,
      f32 radius,
      f32 halfHeight,
      overlay_mark mark,
      overlay_line_sink &sink
    );

    /// <summary>
    /// The edges of a triangle mesh placed by 'worldFromMesh', three per triangle (an edge two triangles share is
    /// handed over by each); a triangle with an index past the positions is skipped, and so are the indices after the
    /// last whole triangle.
    /// </summary>
    [[nodiscard]] bool emit_mesh(
      const math::mat4 &worldFromMesh,
      std::span<const math::vec3> positions,
      std::span<const u32> indices,
      overlay_mark mark,
      overlay_line_sink &sink
    );

    /*-----------------------------------------------------------------------*/
    // Walks of a scene

    /// <summary>
    /// The scene's pick_components (picker.h), looked up by names hashed at compile time: a frame that asks for them
    /// allocates nothing, where a name hashed at run time is interned. Invalid ids in a build without the renderer.
    /// </summary>
    [[nodiscard]] pick_components overlay_pick_components(const scene::scene &scene) noexcept;

    /// <summary>
    /// The Bounds overlay: each active entity's world bounds as a click picks it by (pick_bounds: a mesh's or a
    /// sprite's own, a small box around a camera or a light), SELECTED_BOUNDS for an entity in 'selection', BOUNDS
    /// otherwise, where the sink's view may show them. An entity without such bounds (a group, an empty, a disabled
    /// one) has none.
    /// </summary>
    [[nodiscard]] overlay_walk emit_bounds(
      scene::scene &scene,
      const selection_set &selection,
      overlay_line_sink &sink
    );

    /// <summary>
    /// The Physics overlay: each active entity's collision shape as the physics world builds it, where the sink's view
    /// may show it. A body of colliders follows physics::plan_collider_body: its kept colliders (a box, a sphere, a
    /// capsule, a convex collider's hull from 'hulls', a mesh collider's triangles), each at its offset and rotation,
    /// placed by the entity's world transform, its scale too unless the colliders cannot carry it (the world then
    /// builds the body unscaled, and so it is drawn); TRIGGER for a trigger body (every collider a trigger), COLLIDER
    /// otherwise; nothing while a collision mesh it names is not loaded, nor for a convex hull that makes none. An
    /// entity with a character_controller is its character's capsule (physics::character_capsule_of: at the entity's
    /// position and rotation, its feet at the origin, never scaled), its colliders unused, as the physics world has
    /// it. Also emit the axes, limits and ends of joints in the same walk, using the
    /// live frames in Play. A waiting joint gets a dashed cross. Nothing without physics.
    /// </summary>
    [[nodiscard]] overlay_walk emit_colliders(
      scene::scene &scene,
      convex_hull_cache &hulls,
      overlay_line_sink &sink,
      const physics::physics_world *simulation = nullptr
    );
}
