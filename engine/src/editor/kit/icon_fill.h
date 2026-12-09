#pragma once

#include "conjure/editor/kit/icons.h"

#include "conjure/core/math.h"
#include "conjure/core/types.h"

#include <span>
#include <vector>

// The hole work of a filled icon element (docs/design/04b_editor_widget_kit.md 3.16.6; editor UX round 2, UPDATE): its
// subpaths form one region under its fill rule. Pure and ImGui-free: the registry's mesher (icons.cpp) asks for a plan
// per filled element of two or more rings and emits it, the hole-free parts through ImGui's own concave fill exactly as
// before and the holed groups as the triangles planned here with ImGui's anti-aliasing fringe. Private to the kit.
//
// The plan, for an element's flattened subpaths in pixels (each implicitly closed):
// 1. rings: copies of the subpaths of three or more points without duplicate or collinear points; a copy without area
//    is dropped (the subpaths themselves are kept for the emission);
// 2. if two rings cross, or one crosses itself (a shared vertex or a collinear touching edge is no crossing), the
//    element is drawn as before: each subpath on its own (their union);
// 3. each ring's parent is the smallest ring holding a point just inside it; the winding just inside and outside each
//    ring follows from its ancestors' directions, and the rule says which side is filled; a ring with the same state
//    on both sides is no boundary and is dropped;
// 4. a boundary with a filled inside is an outer, a boundary with a filled outside a hole of its nearest boundary
//    ancestor; outers run clockwise on screen, holes counter-clockwise;
// 5. without a hole anywhere the element is drawn as before; otherwise its hole-free outers are drawn as before from
//    their own subpaths and each outer with holes is planned here:
// 6. its holes, by their largest x, are bridged to a vertex of the outer they can see (to the right), and the bridged
//    polygon is cut into triangles by ear clipping, testing only reflex vertices against each ear.
// Every unit of that work is counted against one fill_budget per icon mesh (one icon at one pixel size): each pair of
// segments the crossing check tests, each containment test (its bounding-box test) and each edge its winding test
// walks, each vertex a bridge search tests and each vertex an ear test tests. Past the budget, or with no ear left to
// cut, the plan is REFUSED and the icon is refused.

namespace conjure::editor::kit {

    /// <summary>
    /// The units of hole work one icon mesh (one icon at one pixel size) may spend over all its elements.
    /// </summary>
    inline constexpr u64 ICON_FILL_WORK_BUDGET = u64{1} << 22;

    /// <summary>
    /// The work an icon mesh has spent on its holes, a count shared by all its elements.
    /// </summary>
    struct fill_budget {
        u64 spent = 0;

        /// <summary>
        /// Spends 'units'; false once more than ICON_FILL_WORK_BUDGET has been spent.
        /// </summary>
        [[nodiscard]] bool spend(u64 units = 1) noexcept {
            spent += units;
            return spent <= ICON_FILL_WORK_BUDGET;
        }
    };

    /// <summary>
    /// An outer ring with its holes, cut into triangles: the rings' points (the outer's first, clockwise on screen,
    /// then each hole's, counter-clockwise), where each ring ends, and three indices into the points per triangle (a
    /// bridge between a hole and its outer repeats indices and adds no point).
    /// </summary>
    struct fill_group {
        std::vector<math::vec2> points = {};
        std::vector<u32> ringEnds = {};             // one past each ring's last point; the next ring starts there
        std::vector<u32> triangles = {};
        usize outerSubpath = 0;                     // the subpath the outer came from: where it is drawn in order
    };

    /// <summary>
    /// How an element's fill is drawn.
    /// </summary>
    enum class fill_outcome : u8 {
        AS_BEFORE = 0,      // every subpath of three or more points on its own, as ImGui's concave fill draws it
        GROUPS,             // the plan's subpaths on their own and its groups from their triangles
        REFUSED             // past the budget, or no ear left: the icon cannot be drawn
    };

    /// <summary>
    /// The plan for one filled element. GROUPS lists the subpaths still drawn on their own (the hole-free outers) and
    /// the holed groups, each in the order of their subpaths.
    /// </summary>
    struct fill_plan {
        fill_outcome outcome = fill_outcome::AS_BEFORE;
        std::vector<usize> ownSubpaths = {};
        std::vector<fill_group> groups = {};
    };

    /// <summary>
    /// Plans the fill of an element's flattened subpaths in pixels under its rule, spending from 'budget' (see the
    /// header comment). An element with at most one subpath of three or more points is AS_BEFORE and spends nothing.
    /// </summary>
    [[nodiscard]] fill_plan plan_fill(
      std::span<const std::vector<math::vec2>> subpaths,
      icon_fill_rule rule,
      fill_budget &budget
    );
}
