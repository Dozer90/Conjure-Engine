#pragma once

#include "editor/core/box_select.h"
#include "editor/core/object_shapes.h"
#include "editor/core/overlay_shapes.h"
#include "editor/core/view_range.h"

#include "conjure/editor/picker.h"

#include "conjure/core/math.h"
#include "conjure/core/uuid.h"
#include "conjure/ecs/component.h"

#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace conjure::editor {

    class editor_context;

    // What 'entity', whose component set is 'mask', draws in its own space: the authored local_bounds, else the mesh
    // asset's or the sprite quad's own bounds. An invalid box when neither is known.
    [[nodiscard]] math::aabb drawn_box(
      const ecs::world &world,
      const pick_components &ids,
      const ecs::component_mask &mask,
      ecs::entity entity
    );

    // The upright box in the world around a picked box: what pick_bounds gives.
    [[nodiscard]] math::aabb world_box(const pick_box &box) noexcept;

    // The picker's box with the pose already composed by the Scene view, including for inactive objects.
    [[nodiscard]] std::optional<pick_box> prepared_box(
      const scene::scene &scene,
      const pick_components &ids,
      ecs::entity entity,
      const math::mat4 &pose
    );

    struct scene_icon {
        core::uuid guid = {};
        math::vec3 position = math::vec3(0.0f);
        std::string_view name = {};
        std::optional<math::vec3> tint = {};
        bool active = true;
        bool hasBox = false;
    };

    // Only the primary selection needs a frame for editing. Keep the composed axes from the same
    // hierarchy walk that placed its shape, without adding a matrix to every light in the scene.
    struct shape_target {
        object_shape shape = {};
        ecs::entity entity = {};
        ecs::component_id component = {};
        math::mat3 axes = math::mat3(1.0f);
    };

    // Scene-only scratch. Collect once before rendering and reuse for the picture's overlays.
    class scene_view_items {
        private:
            struct bound {
                math::aabb box = {};
                core::uuid guid = {};
                view_sphere sphere = {};
            };

            std::vector<box_target> mTargets = {};
            std::vector<bound> mBounds = {};
            overlay_walk mWalk = {};
            std::vector<scene_icon> mIcons = {};
            std::vector<object_shape> mShapes = {};
            std::vector<scene_mark> mMarks = {};
            std::optional<shape_target> mTarget = {};

        public:
            [[nodiscard]] const std::optional<shape_target> &target() const noexcept {
                return mTarget;
            }

            void collect(
              editor_context &context, bool overlays = true, bool precise = false, bool includeIcons = true
            );

            [[nodiscard]] std::span<const box_target> targets() const noexcept {
                return mTargets;
            }

            // Count a projected icon only when its object has no pick box of its own.
            [[nodiscard]] usize candidates(usize boxes) const noexcept;

            // An icon shows while its object's position is in 'range', whichever way the camera looks.
            void project(
              const math::mat4 &clipFromWorld, bool show, bool twoD = false, const view_range &range = {}
            );

            [[nodiscard]] std::span<const scene_icon> icons() const noexcept {
                return mIcons;
            }

            // The lights' and cameras' shapes, collected with the icons, the nearest to the editor's camera first.
            [[nodiscard]] std::span<const object_shape> shapes() const noexcept {
                return mShapes;
            }

            [[nodiscard]] std::span<const scene_mark> marks() const noexcept {
                return mMarks;
            }

            [[nodiscard]] std::optional<core::uuid> hit(
              const math::vec2 &uv, const math::vec2 &size, f32 diameter
            ) const;
            // The boxes of the objects in 'range', which are the drawn ones.
            [[nodiscard]] overlay_walk draw_bounds(
              const selection_set &selection, overlay_line_sink &sink, const view_range &range = {}
            ) const;
    };

    // Headless view requests have no panel to supply the projection.
    void fit_editor_view(editor_context &context);
}
