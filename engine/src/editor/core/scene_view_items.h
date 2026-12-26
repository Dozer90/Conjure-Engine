#pragma once

#include "editor/core/overlay_shapes.h"

#include "conjure/editor/picker.h"

#include "conjure/core/math.h"
#include "conjure/core/uuid.h"
#include "conjure/ecs/component.h"

#include <optional>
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

    // The picker's bounds with the pose already composed by the Scene view, including for inactive objects.
    [[nodiscard]] std::optional<math::aabb> prepared_bounds(
      const scene::scene &scene,
      const pick_components &ids,
      ecs::entity entity,
      const math::mat4 &pose
    );

    // Scene-only scratch. Collect once before rendering and reuse for the picture's overlays.
    class scene_view_items {
        private:
            struct bound {
                math::aabb box = {};
                core::uuid guid = {};
            };

            std::vector<bound> mBounds = {};
            overlay_walk mWalk = {};

        public:
            void collect(editor_context &context, bool overlays = true);
            [[nodiscard]] overlay_walk draw_bounds(const selection_set &selection, overlay_line_sink &sink) const;
    };

    // Headless view requests have no panel to supply the projection.
    void fit_editor_view(editor_context &context);
}
