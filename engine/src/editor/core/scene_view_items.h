#pragma once

#include "editor/core/overlay_shapes.h"

#include "conjure/editor/picker.h"

#include "conjure/core/math.h"
#include "conjure/core/uuid.h"

#include <optional>
#include <vector>

namespace conjure::editor {

    class editor_context;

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
