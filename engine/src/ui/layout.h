#pragma once

#include "conjure/ui/layout_axis.h"
#include "conjure/ui/providers.h"
#include "ui/elements/elements.h"

#include "conjure/core/math.h"
#include "conjure/core/types.h"

// Step 4.7 (docs/design/19_ui_system.md 11.1, 11.3, 11.5, 12.4): places every element of a tree in its parent's
// rectangle, the root in the context's surface, one axis at a time through arrange_axis. FIT content is measured only
// when it, the scale or a label's family changed, so a steady tree measures nothing; a tree with no change and the
// same surface and scale is not laid out at all.
//
//   if (detail::layout_tree(tree, {.surface = context.layout_surface(), .scale = context.scale()}, services)) {
//       ++counters.layoutsRun;
//   }

namespace conjure::ui::detail {

    /// <summary>
    /// The surface a tree is laid out in (pixels of the context's target) and the context's scale (11.3).
    /// </summary>
    struct layout_frame {
        math::rect surface = {};
        f32 scale = 0.0f;
    };

    /// <summary>
    /// What measuring reads: the text services and the image metrics provider (null: FIT images measure 0).
    /// </summary>
    struct layout_services {
        text_services text = {};
        const image_metrics_provider *images = nullptr;
    };

    /// <summary>
    /// A node's placement on one axis as arrange_axis reads it, with the STRETCH end a binding set.
    /// </summary>
    [[nodiscard]] axis_rule axis_rule_of(const axis_placement &placement, f32 boundEnd) noexcept;

    /// <summary>
    /// Lays the tree out when it needs it (element_tree::needs_layout); returns whether it did. A FIT image whose
    /// metrics are not known yet measures 0 and the tree asks again at the next layout.
    /// </summary>
    bool layout_tree(element_tree &tree, const layout_frame &frame, const layout_services &services);
}
