#pragma once

#include "conjure/ui/context.h"
#include "conjure/ui/layout_axis.h"
#include "conjure/ui/providers.h"
#include "ui/elements/elements.h"

#include "conjure/core/math.h"
#include "conjure/core/types.h"

// Step 4.7 (docs/design/19_ui_system.md 11.1, 11.3, 11.5, 12.4): measures a tree from its leaves up and places every
// element in the content rectangle of its parent (its rectangle less the padding), the root in the context's surface
// or in its aspect frame there, one axis at a time through arrange_axis. Text and images are measured only when they,
// the scale or a label's family changed and a size follows them, so a steady tree measures nothing; a tree with no
// change and the same surface and scale is not laid out at all.
//
// A FIT element takes what it holds and its padding: its text, its image, or the largest of what its shown children
// ask for. A child asks for its own size, and for its position or its insets beside it, wherever it is anchored: a
// parent's size never follows an anchor, which a binding may move every frame. An image that only follows its box
// (stretched over its parent, or FILL in a box of its own) asks for its slice's corners, its padding and its "min": a
// picture behind the text of a FIT panel leaves the panel at the text's size. A FIT safe area asks for the context's
// insets as well.
//
// A container (11.2) places its children itself, from their sizes, their "align" and their margins. Along the axis it
// runs on, a child takes its size or, as FILL, a share of what is left; in a box of its own (a cell, a line's height, a
// pane, the other axis) it is stretched or aligned. A FIT container asks for its children one after another: a wrap on
// one line, a grid of cells in one row, a split in the room where its ratio gives both panes what they ask. A FIT row
// is as long as sharing by weight needs to give each FILL child what it holds, so two of them are as wide as the wider
// one. On a line of a wrap a FILL child has at least what it holds, and a share of what the line leaves.
//
// A root with an aspect frame (11.3) stands in the largest rectangle of that shape in the middle of the surface, and
// the document is scaled to it. A "fullBleed" node is placed in the whole surface, however deep in the tree, past the
// frame, the safe area and its parent, whose size does not follow it; on a child its container arranges it has no
// effect, and the import says so. A FIT safe area asks for no more of an inset than the bars leave to keep clear.
//
//   if (detail::layout_tree(tree, detail::layout_frame_of(context, tree), services)) {
//       ++counters.layoutsRun;
//   }

namespace conjure::ui::detail {

    /// <summary>
    /// The surface a tree is laid out in (pixels of the context's target), the context's scale and what a safe area
    /// keeps clear at each edge of the surface (11.3).
    /// </summary>
    struct layout_frame {
        math::rect surface = {};
        f32 scale = 0.0f;
        insets safeArea = {};
        math::rect root = {};               // where the root stands: its aspect frame; empty for the whole surface
    };

    /// <summary>
    /// The largest rectangle in the middle of 'surface' whose width over height is at least 'aspectMin' and at most
    /// 'aspectMax' (11.3; 0 for no bound), in whole pixels: 'surface' itself when it is within them, or where no more
    /// than a pixel would be left over.
    /// </summary>
    [[nodiscard]] math::rect aspect_frame(const math::rect &surface, f32 aspectMin, f32 aspectMax) noexcept;

    /// <summary>
    /// Where and at which scale a context lays 'tree' out: on its layout surface, the root in its document's aspect
    /// frame and scaled to that.
    /// </summary>
    [[nodiscard]] layout_frame layout_frame_of(const ui_context &context, const element_tree &tree) noexcept;

    /// <summary>
    /// What measuring reads: the text services and the image metrics provider (null: FIT images measure 0).
    /// </summary>
    struct layout_services {
        text_services text = {};
        const image_metrics_provider *images = nullptr;
    };

    /// <summary>
    /// A node's placement on one axis as arrange_axis reads it, with the anchor (a STRETCH axis's start) and the
    /// STRETCH end a binding set.
    /// </summary>
    [[nodiscard]] axis_rule axis_rule_of(const axis_placement &placement, f32 boundAnchor, f32 boundEnd) noexcept;

    /// <summary>
    /// Lays the tree out when it needs it (element_tree::needs_layout); returns whether it did. An image whose metrics
    /// are not known yet measures 0, and while a size follows it the tree is laid out again until they are. A sliced
    /// image no size follows waits for nothing: it is drawn whole until invalidate_content().
    /// </summary>
    bool layout_tree(element_tree &tree, const layout_frame &frame, const layout_services &services);
}
