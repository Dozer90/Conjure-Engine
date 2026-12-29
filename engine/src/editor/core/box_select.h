#pragma once

#include "editor/core/view_range.h"

#include "conjure/editor/editor_context.h"
#include "conjure/editor/picker.h"
#include "conjure/editor/user_settings.h"

#include "conjure/core/math.h"
#include "conjure/core/types.h"
#include "conjure/core/uuid.h"
#include "conjure/ecs/entity.h"

#include <array>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

// Selecting with a box drawn in the Scene view (docs/design/04_editor.md 3.8, #381): which of the entities a click
// can pick a rectangle of the view takes, in the user's style (box_selection), and what the selection becomes. The
// Scene panel's drag and the command selection.box share it. Everything is judged as the view shows it: an entity's
// bounds turn with it, what lies behind the eye, nearer than the near plane or past the far limit counts for nothing,
// and what is hidden behind something else counts like the rest. The far limit is the picture's (view_range.h): in
// perspective an object is within it, and then all of it counts, or it is not, and in an orthographic view it is the
// flat far plane, which cuts. A camera or a light is a mark and no picture, so an orthographic view,
// which shows every depth at one place, takes it wherever it stands: a 2D game's camera is as far out as the
// editor's. Precise Intersect refines only the bounds crossing an edge (box_precision.h).
// Private to the editor's libraries. Main thread.

namespace conjure::scene {
    class scene;
}

namespace conjure::editor {

    // A screen sprite uses pixels even when its owner also presents a mesh in the world.
    struct screen_picture {
        math::mat4 pose = math::mat4(1.0f);
        math::vec2 size = {};
    };

    struct screen_hit {
        core::uuid guid = {};
        usize screenOnly = 0;
    };

    [[nodiscard]] screen_hit pick_screen(const scene::scene &scene, const math::vec2 &uv, f32 aspect, u32 height);

    /// <summary>
    /// An entity a box can take: where its origin is, and the corners of the bounds a click picks it by, turned with it
    /// (find_pick_box), both in the world; 'drawn' is pick_box's, and 'sphere' says whether it is in range (sphere_of).
    /// </summary>
    struct box_candidate {
        core::uuid guid = {};
        math::vec3 origin = math::vec3(0.0f);
        std::array<math::vec3, 8> corners = {};
        bool drawn = true;
        view_sphere sphere = {};
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        std::optional<screen_picture> screen = {};
        bool world = true;
#endif
    };

    /// <summary>
    /// Every entity a click can pick (gather_pick_candidates) that carries a guid. One walk of the scene.
    /// </summary>
    [[nodiscard]] std::vector<box_candidate> gather_box_candidates(const scene::scene &scene);

    /// <summary>
    /// What a box is drawn in: the picture's clip-from-world matrix (reverse-Z), the view's width over its height, and
    /// how far a perspective view reaches.
    /// </summary>
    struct box_view {
        math::mat4 clipFromWorld = math::mat4(1.0f);
        f32 aspect = 1.0f;
        view_range range = {};
        u32 height = 720;

        [[nodiscard]] bool operator==(const box_view &) const = default;
    };

    /// <summary>
    /// The picture the editor's camera shows at a width over height.
    /// </summary>
    [[nodiscard]] box_view box_view_of(const editor_camera &camera, f32 aspect, u32 height = 720) noexcept;

    /// <summary>
    /// A box by two opposite corners, the one the drag began at first, in the view's own coordinates: (0, 0) at its top
    /// left, (1, 1) at its bottom right.
    /// </summary>
    struct box_area {
        math::vec2 from = math::vec2(0.0f);
        math::vec2 to = math::vec2(0.0f);

        [[nodiscard]] bool operator==(const box_area &) const = default;
    };

    // Held only for this frame. No component or asset pointers survive an edit or a reload.
    struct box_target {
        ecs::entity entity = {};
        math::mat4 pose = math::mat4(1.0f);
    };

    [[nodiscard]] inline bool precise_intersect(box_selection style, bool requested) noexcept {
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        return requested && style == box_selection::INTERSECT;
#else
        (void) style;
        (void) requested;
        return false;
#endif
    }

    // Classify a drawable before reading its triangles or pixels. A boundary may cut off empty space.
    enum class box_relation : u8 {
        OUTSIDE,
        BOUNDARY,
        SURROUNDS,
        ENCLOSED
    };

    [[nodiscard]] box_relation classify_box(
      const math::aabb &local, const math::mat4 &clipFromLocal, const box_area &area, bool submesh = false
    ) noexcept;

    // An orthographic selection box takes undrawn candidates by XY alone, even at the eye.
    [[nodiscard]] inline bool scene_mark_uses_depth(const math::mat4 &clipFromWorld) noexcept {
        return clipFromWorld[0][3] != 0.0f || clipFromWorld[1][3] != 0.0f || clipFromWorld[2][3] != 0.0f;
    }

    // Projected Scene icon, by reverse depth and index into the current drawing data.
    struct scene_mark {
        core::uuid guid = {};
        math::vec2 uv = math::vec2(0.0f);
        f32 depth = 0.0f;
        usize index = 0;
        f32 diameter = 0.0f;
    };

    /// <summary>
    /// Whether the box takes the entity. INTERSECT: it meets an edge of the bounds, as seen, or holds them; bounds that
    /// fill the whole box do not count, so a background is not taken with everything drawn over it. ORIGIN: the origin
    /// is in it. ENCOMPASS: it holds all of the bounds.
    /// </summary>
    [[nodiscard]] bool box_takes(
      const box_candidate &candidate,
      const box_view &view,
      const box_area &area,
      box_selection style
    ) noexcept;

    /// <summary>
    /// The guids of the candidates the box takes, in their order but for the one whose origin is seen nearest to where
    /// the box began, which comes last.
    /// </summary>
    [[nodiscard]] std::vector<core::uuid> box_select(
      std::span<const box_candidate> candidates,
      const box_view &view,
      const box_area &area,
      box_selection style,
      std::span<const scene_mark> marks = {}
    );

    /// <summary>
    /// What a box does with the selection there is.
    /// </summary>
    enum class box_mode : u8 {
        REPLACE = 0,
        ADD,            // Shift
        TOGGLE          // Ctrl: each entity taken goes in or out
    };

    /// <summary>
    /// The wire name of a mode ("replace"), and the mode of a wire name.
    /// </summary>
    [[nodiscard]] std::string_view to_string(box_mode mode) noexcept;
    [[nodiscard]] std::optional<box_mode> parse_box_mode(std::string_view text) noexcept;

    /// <summary>
    /// The selection after a box took 'taken' (box_select), each guid once. The last guid is the new active entity: the
    /// one that was active where it stays selected, else the last one that came in, else the lowest, as after a click
    /// that takes the active one away.
    /// </summary>
    [[nodiscard]] std::vector<core::uuid> selection_after_box(
      const selection_set &selection,
      std::span<const core::uuid> taken,
      box_mode mode
    );
}
