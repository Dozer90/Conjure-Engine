#include "conjure/ui/layout_axis.h"
#include "ui/layout.h"
#include "ui/model/layout_solver.h"

#include "conjure/text/text_layout.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <optional>
#include <span>

namespace conjure::ui::detail {

    axis_rule axis_rule_of(const axis_placement &placement, f32 boundAnchor, f32 boundEnd) noexcept {
        axis_rule rule = {};
        rule.mode = placement.placement == axis_placement::mode::POINT ? axis_mode::POINT : axis_mode::STRETCH;
        rule.size = placement.size == axis_placement::size_mode::FIXED ? axis_size::FIXED : axis_size::FIT;
        rule.anchor = boundAnchor;
        rule.anchorEnd = boundEnd;
        if (rule.mode == axis_mode::STRETCH && boundAnchor > boundEnd && boundAnchor != placement.anchor) {
            rule.anchor = boundEnd;     // a start that a binding moved stops at the end (11.1)
        }
        rule.position = placement.position;
        rule.insetStart = placement.insetStart;
        rule.insetEnd = placement.insetEnd;
        rule.sizeValue = placement.sizeValue;
        rule.sizeMin = placement.sizeMin;
        rule.sizeMax = placement.sizeMax;
        return rule;
    }

    namespace {

        // Up to this many pixels over, a frame takes the whole length: no line of one pixel stands beside it. The
        // project's own framing gives up one pixel after rounding, so up to 1.5 before it, and a document writes 16:9
        // as 1.7778, which is a little more.
        constexpr f32 LAYOUT_LEAST_BARS = 1.6f;
    }

    math::rect aspect_frame(const math::rect &surface, f32 aspectMin, f32 aspectMax) noexcept {
        if (surface.is_empty()) {
            return surface;
        }
        const math::vec2 size = surface.size();
        // A bound no pixel is wide enough for still leaves one.
        const auto fitted = [](f32 length, f32 most) {
            if (most - length <= LAYOUT_LEAST_BARS) {
                return most;
            }
            return std::clamp(std::round(length), std::min(1.0f, most), most);
        };
        math::vec2 kept = size;
        if (aspectMax > 0.0f && size.x > size.y * aspectMax) {
            kept.x = fitted(size.y * aspectMax, size.x);
        } else if (aspectMin > 0.0f && size.x < size.y * aspectMin) {
            kept.y = fitted(size.x / aspectMin, size.y);
        }
        const math::vec2 spare = (size - kept) * 0.5f;
        const math::vec2 corner = surface.min + math::vec2(std::floor(spare.x), std::floor(spare.y));
        return {.min = corner, .max = corner + kept};
    }

    layout_frame layout_frame_of(const ui_context &context, const element_tree &tree) noexcept {
        const math::rect &surface = context.layout_surface();
        const ui_program *program = tree.program();
        const math::rect root =
          program != nullptr ? aspect_frame(surface, program->aspectMin, program->aspectMax) : surface;
        return {
          .surface = surface,
          .scale = context.scale_in(root),
          .safeArea = context.desc().safeArea,
          .root = root,
        };
    }

    namespace {

        // What a node's text or image takes, measured again when it may have changed. Returns false for an image whose
        // metrics are not known yet.
        bool layout_measure_content(
          element &measured,
          const program_node &node,
          f32 scale,
          bool rescaled,
          const layout_services &services
        ) {
            // A label whose measure came from another family than the one it resolves to (a family that finished
            // loading) measures again.
            const text::font_family *family =
              measured.type == node_type::LABEL ? &resolve_family(services.text.fonts, measured.font) : nullptr;
            const bool refamilied = family != nullptr && family->identity() != measured.measuredFamily;
            if (measured.contentValid && !rescaled && !refamilied) {
                return true;
            }
            measured.content = math::vec2(0.0f);
            measured.contentValid = true;
            if (family != nullptr) {
                measured.content = measure_label(measured, node, scale, services.text.layouts, *family);
                measured.measuredFamily = family->identity();
            } else if (measured.type == node_type::IMAGE) {
                const std::optional<math::vec2> size = measure_image(measured, services.images, scale);
                measured.content = size.value_or(math::vec2(0.0f));
                measured.contentValid = size.has_value();
            }
            return measured.contentValid;
        }

        // Pixels by which a row that was measured from its items may come out narrower than them: rounding of edges.
        constexpr f32 LAYOUT_ROW_SLACK = 1.0f / 64.0f;

        // A split whose ratio gives a pane less than this share of the room gives it its minimum: no room is large
        // enough for the ratio to do it.
        constexpr f32 LAYOUT_LEAST_SHARE = 0.01f;

        // Whether an image on an axis only follows the box it is in: a STRETCH anchor, or a FILL where its container
        // gives it a box of its own (a cell, a line's height, a pane, the other axis). Its pixels ask for nothing
        // there, or a FIT parent would never be smaller than the picture behind its text.
        bool layout_follows_box(
          std::span<const program_node> nodes,
          const program_node &node,
          usize axis
        ) noexcept {
            if (node.type != node_type::IMAGE) {
                return false;
            }
            const axis_placement &placement = axis == 0 ? node.x : node.y;
            const container_layout around =
              node.parent != PROGRAM_NONE ? nodes[node.parent].container : container_layout{};
            if (!arranges_children(around.kind)) {
                return placement.placement == axis_placement::mode::STRETCH;
            }
            const container_axis which = axis == 0 ? container_axis::ROW : container_axis::COLUMN;
            const bool shares = runs_along_an_axis(around.kind) && running_axis(around) == which;
            return placement.size == axis_placement::size_mode::FILL && !shares;
        }

        // Whether the element's own size, or its parent's, follows what its text or image takes.
        bool layout_asks_content(
          std::span<const program_node> nodes,
          const program_node &node,
          const element &each
        ) noexcept {
            return (each.measured[0] && !layout_follows_box(nodes, node, 0)) ||
              (each.measured[1] && !layout_follows_box(nodes, node, 1));
        }

        bool layout_is_sliced(const program_node &node) noexcept {
            return std::any_of(node.slice.begin(), node.slice.end(), [](u16 pixels) { return pixels != 0; });
        }

        // The room a container has for its children on an axis, as its two edges.
        struct layout_box {
            f32 from = 0.0f;
            f32 to = 0.0f;
        };

        // The end of a container's last child: the container's own edge where the two differ by rounding alone, so that
        // no line of the container shows beside the child.
        f32 layout_last_end(f32 end, f32 edge) noexcept {
            return std::abs(edge - end) <= LAYOUT_ROW_SLACK ? edge : end;
        }

        // One tree's measuring and placing, an axis at a time. Lengths are pixels unless a name says otherwise.
        class layout_pass {
            private:
                std::span<element> mElements = {};
                std::span<const program_node> mNodes = {};
                layout_scratch &mScratch;
                layout_frame mFrame = {};

            public:
                layout_pass(element_tree &tree, const layout_frame &frame) noexcept :
                    mElements(tree.elements()),
                    mNodes(tree.program() != nullptr ? std::span<const program_node>(tree.program()->nodes)
                                                     : std::span<const program_node>()),
                    mScratch(tree.scratch()),
                    mFrame(frame) {
                    if (mFrame.root.is_empty()) {
                        mFrame.root = mFrame.surface;
                    }
                }

                // Where the root stands.
                [[nodiscard]] const math::rect &root() const noexcept {
                    return mFrame.root;
                }

            public:
                // From the last node to the first, so that every child has asked before its parent answers.
                void measure(i32 axis) {
                    for (usize index = mElements.size(); index-- > 0;) {
                        const program_node &node = mNodes[index];
                        const axis_placement &placement = placement_of(node, axis);
                        const bool stretched = placement.placement == axis_placement::mode::STRETCH && !arranged(node);
                        element &asking = mElements[index];
                        f32 size = 0.0f;
                        if (!stretched && placement.size == axis_placement::size_mode::FIXED) {
                            size = clamped(placement.sizeValue * mFrame.scale, placement);
                        } else if (asking.measured[static_cast<usize>(axis)]) {
                            const f32 held = std::max(own_content(index, axis), held_by_children(index, axis));
                            const f32 around = padding_before(node, axis) + padding_after(node, axis);
                            size = clamped(held + around + kept_clear(index, axis), placement);
                        }
                        asking.measure[axis] = size;
                    }
                }

                // From the first node to the last, so that every parent stands before its children are placed in it. A
                // container places its children when its own turn comes.
                void arrange(i32 axis) {
                    for (usize index = 0; index < mElements.size(); ++index) {
                        const program_node &node = mNodes[index];
                        if (!arranged(node)) {
                            place_anchored(index, axis);
                        }
                        inset(index, axis);
                        if (arranges_children(node.container.kind)) {
                            place_children(index, axis);
                        }
                    }
                }

            private:
                [[nodiscard]] static const axis_placement &placement_of(const program_node &node, i32 axis) noexcept {
                    return axis == 0 ? node.x : node.y;
                }

                // Whether the node's parent places it.
                [[nodiscard]] bool arranged(const program_node &node) const noexcept {
                    return node.parent != PROGRAM_NONE && arranges_children(mNodes[node.parent].container.kind);
                }

                [[nodiscard]] f32 clamped(f32 size, const axis_placement &placement) const noexcept {
                    return clamp_axis_size(size, placement.sizeMin, placement.sizeMax, mFrame.scale);
                }

                [[nodiscard]] f32 padding_before(const program_node &node, i32 axis) const noexcept {
                    return node.padding[static_cast<usize>(axis)] * mFrame.scale;
                }

                [[nodiscard]] f32 padding_after(const program_node &node, i32 axis) const noexcept {
                    return node.padding[static_cast<usize>(axis) + 2] * mFrame.scale;
                }

                // A split and a scroll view use no margins of their children (11.1).
                [[nodiscard]] bool uses_margin(const program_node &child) const noexcept {
                    const container_kind around = mNodes[child.parent].container.kind;
                    return around != container_kind::SPLIT && around != container_kind::SCROLL_VIEW;
                }

                [[nodiscard]] f32 margin_before(u16 child, i32 axis) const noexcept {
                    const program_node &node = mNodes[child];
                    return uses_margin(node) ? node.margin[static_cast<usize>(axis)] * mFrame.scale : 0.0f;
                }

                [[nodiscard]] f32 margin_after(u16 child, i32 axis) const noexcept {
                    const program_node &node = mNodes[child];
                    return uses_margin(node) ? node.margin[static_cast<usize>(axis) + 2] * mFrame.scale : 0.0f;
                }

                // What a child asks of its container: its size and its margins.
                [[nodiscard]] f32 asked(u16 child, i32 axis) const noexcept {
                    return mElements[child].measure[axis] + margin_before(child, axis) + margin_after(child, axis);
                }

                [[nodiscard]] f32 most_asked(std::span<const u16> children, i32 axis) const noexcept {
                    f32 most = 0.0f;
                    for (const u16 child : children) {
                        most = std::max(most, asked(child, axis));
                    }
                    return most;
                }

                // The children that take space, in tree order; a hidden one takes none (11.5). They stay valid until
                // the next call.
                [[nodiscard]] std::span<const u16> shown_children(usize index) {
                    mScratch.children.clear();
                    for (u16 child = mNodes[index].firstChild; child != PROGRAM_NONE;
                         child = mNodes[child].nextSibling) {
                        if (mElements[child].visible) {
                            mScratch.children.push_back(child);
                        }
                    }
                    return mScratch.children;
                }

                [[nodiscard]] static bool runs_along(const container_layout &container, i32 axis) noexcept {
                    return running_axis(container) == (axis == 0 ? container_axis::ROW : container_axis::COLUMN);
                }

                // The text's or the image's pixels; of an image that only follows its box, what its corners take.
                [[nodiscard]] f32 own_content(usize index, i32 axis) const noexcept {
                    const usize side = static_cast<usize>(axis);
                    const program_node &node = mNodes[index];
                    if (!layout_follows_box(mNodes, node, side)) {
                        return mElements[index].content[axis];
                    }
                    return (static_cast<f32>(node.slice[side]) + static_cast<f32>(node.slice[side + 2])) * mFrame.scale;
                }

                // Whether the surface, not the root's frame, holds the node: it bleeds or stands in one that does.
                [[nodiscard]] bool leaves_frame(usize index) const noexcept {
                    for (usize at = index; at != PROGRAM_NONE; at = mNodes[at].parent) {
                        if (bleeds(mNodes, mNodes[at])) {
                            return true;
                        }
                    }
                    return false;
                }

                // What a safe area keeps clear beside its content: the context's insets, already pixels, less what the
                // bars beside the root's frame keep clear of them.
                [[nodiscard]] f32 kept_clear(usize index, i32 axis) const noexcept {
                    if (mNodes[index].container.kind != container_kind::SAFE_AREA) {
                        return 0.0f;
                    }
                    const insets &safe = mFrame.safeArea;
                    const f32 before = axis == 0 ? safe.left : safe.top;
                    const f32 after = axis == 0 ? safe.right : safe.bottom;
                    if (leaves_frame(index)) {
                        return before + after;
                    }
                    return std::max(before - (mFrame.root.min[axis] - mFrame.surface.min[axis]), 0.0f) +
                      std::max(after - (mFrame.surface.max[axis] - mFrame.root.max[axis]), 0.0f);
                }

                // A child as an item of a row, its margins with it. On a line of a wrap a FILL child has at least what
                // it holds, as the lines break by that.
                [[nodiscard]] axis_item item_of(u16 child, i32 axis, bool onLine) const noexcept {
                    const axis_placement &placement = placement_of(mNodes[child], axis);
                    if (placement.size != axis_placement::size_mode::FILL) {
                        return {.size = axis_size::FIXED, .value = asked(child, axis)};
                    }
                    const f32 margins = margin_before(child, axis) + margin_after(child, axis);
                    const bool capped = placement.sizeMax < std::numeric_limits<f32>::max();
                    return {
                      .size = axis_size::FILL,
                      .weight = placement.weight,
                      .sizeMin = onLine ? asked(child, axis) : placement.sizeMin * mFrame.scale + margins,
                      .sizeMax = capped ? placement.sizeMax * mFrame.scale + margins : placement.sizeMax,
                    };
                }

                /*---------------------------------------------------------------------------*/
                // Wrap and grid

                // How many children from the first on stand on one line of a wrap 'width' wide: at least one.
                [[nodiscard]] usize wrap_line(std::span<const u16> children, f32 width, f32 gap) const noexcept {
                    f32 used = asked(children.front(), 0);
                    usize count = 1;
                    while (count < children.size() &&
                           used + gap + asked(children[count], 0) <= width + LAYOUT_ROW_SLACK) {
                        used += gap + asked(children[count], 0);
                        ++count;
                    }
                    return count;
                }

                // How many columns a grid has: its number, or as many cells as its width holds, at least one.
                [[nodiscard]] usize grid_columns(usize index, usize children) const noexcept {
                    const container_layout &grid = mNodes[index].container;
                    if (grid.columns > 0) {
                        return grid.columns;
                    }
                    const f32 step = (grid.cellSize[0] + grid.gap) * mFrame.scale;
                    const f32 room = mElements[index].inner.width() + grid.gap * mFrame.scale + LAYOUT_ROW_SLACK;
                    if (!(step > 0.0f) || children < 2) {
                        return 1;
                    }
                    return static_cast<usize>(std::clamp(room / step, 1.0f, static_cast<f32>(children)));
                }

                // A row of a grid is as high as its cells, or as its tallest child where only their number is given.
                [[nodiscard]] f32 grid_row(const container_layout &grid, std::span<const u16> row) const noexcept {
                    return grid.columns > 0 ? most_asked(row, 1) : grid.cellSize[1] * mFrame.scale;
                }

                [[nodiscard]] static std::span<const u16> row_at(
                  std::span<const u16> children,
                  usize first,
                  usize length
                ) noexcept {
                    return children.subspan(first, std::min(length, children.size() - first));
                }

                /*---------------------------------------------------------------------------*/
                // Measuring

                // What a node's shown children take of it on an axis, its padding aside.
                [[nodiscard]] f32 held_by_children(usize index, i32 axis) {
                    const container_layout &container = mNodes[index].container;
                    const std::span<const u16> children = shown_children(index);
                    if (children.empty()) {
                        return 0.0f;
                    }
                    const f32 gap = container.gap * mFrame.scale;
                    switch (container.kind) {
                        case container_kind::NONE:
                        case container_kind::SAFE_AREA:
                            return held_anchored(children, axis);
                        case container_kind::STACK:
                        case container_kind::SCROLL_VIEW:
                            return runs_along(container, axis) ? held_in_row(children, axis, gap)
                                                               : most_asked(children, axis);
                        case container_kind::WRAP:
                            return axis == 0 ? held_on_line(children, gap) : held_in_lines(index, children, gap);
                        case container_kind::GRID:
                            return held_in_grid(index, children, axis, gap);
                        case container_kind::SPLIT:
                            return runs_along(container, axis) ? held_in_split(index, children, axis)
                                                               : most_asked(children, axis);
                        case container_kind::OVERLAY:
                            return most_asked(children, axis);
                    }
                    return 0.0f;
                }

                // An anchored child asks for its size, and for its position or its insets beside it.
                [[nodiscard]] f32 held_anchored(std::span<const u16> children, i32 axis) const noexcept {
                    f32 most = 0.0f;
                    for (const u16 child : children) {
                        if (bleeds(mNodes, mNodes[child])) {
                            continue;       // the surface places it, not this element
                        }
                        const axis_placement &placement = placement_of(mNodes[child], axis);
                        const f32 beside = placement.placement == axis_placement::mode::POINT
                          ? std::abs(placement.position)
                          : placement.insetStart + placement.insetEnd;
                        most = std::max(most, mElements[child].measure[axis] + beside * mFrame.scale);
                    }
                    return most;
                }

                // The least a row takes in which sharing by weight gives every FILL child what it holds. The one that
                // needs the most for its weight sets the share; one whose share passes its maximum stops there.
                [[nodiscard]] f32 held_in_row(std::span<const u16> children, i32 axis, f32 gap) const noexcept {
                    f32 share = 0.0f;       // pixels for a weight of 1
                    for (const u16 child : children) {
                        const axis_item item = item_of(child, axis, false);
                        if (item.size == axis_size::FILL) {
                            share = std::max(share, (asked(child, axis) - item.sizeMin) / item.weight);
                        }
                    }
                    f32 total = gap * static_cast<f32>(children.size() - 1);
                    for (const u16 child : children) {
                        const axis_item item = item_of(child, axis, false);
                        const f32 filled = std::min(item.sizeMin + share * item.weight, item.sizeMax);
                        total += item.size == axis_size::FILL ? filled : item.value;
                    }
                    return total;
                }

                [[nodiscard]] f32 held_on_line(std::span<const u16> children, f32 gap) const noexcept {
                    f32 total = gap * static_cast<f32>(children.size() - 1);
                    for (const u16 child : children) {
                        total += asked(child, 0);
                    }
                    return total;
                }

                // The height of a wrap's lines at the width it was given.
                [[nodiscard]] f32 held_in_lines(usize index, std::span<const u16> children, f32 gap) const noexcept {
                    const f32 width = mElements[index].inner.width();
                    f32 total = -gap;
                    for (std::span<const u16> rest = children; !rest.empty();) {
                        const usize count = wrap_line(rest, width, gap);
                        total += most_asked(rest.first(count), 1) + gap;
                        rest = rest.subspan(count);
                    }
                    return total;
                }

                // A FIT grid of cells asks for one row of them all.
                [[nodiscard]] f32 held_in_grid(
                  usize index,
                  std::span<const u16> children,
                  i32 axis,
                  f32 gap
                ) const noexcept {
                    const container_layout &grid = mNodes[index].container;
                    if (axis == 0) {
                        const f32 cell = grid.columns > 0 ? most_asked(children, axis)
                                                          : grid.cellSize[0] * mFrame.scale;
                        const f32 columns = static_cast<f32>(grid.columns > 0 ? grid.columns : children.size());
                        return cell * columns + gap * (columns - 1.0f);
                    }
                    const usize columns = grid_columns(index, children.size());
                    f32 total = -gap;
                    for (usize first = 0; first < children.size(); first += columns) {
                        total += grid_row(grid, row_at(children, first, columns)) + gap;
                    }
                    return total;
                }

                // The room in which the split's ratio gives each pane what it asks, and never less than its minimum.
                [[nodiscard]] f32 held_in_split(usize index, std::span<const u16> panes, i32 axis) const noexcept {
                    if (panes.size() < 2) {
                        return asked(panes.front(), axis);
                    }
                    const container_layout &split = mNodes[index].container;
                    const f32 ratio = mElements[index].splitRatio;
                    f32 room = 0.0f;
                    f32 shared = 0.0f;
                    const auto add_pane = [&](u16 pane, f32 share, f32 minimum) {
                        const f32 wanted = asked(pane, axis);
                        if (wanted <= minimum || share < LAYOUT_LEAST_SHARE) {
                            room += minimum;
                            return;
                        }
                        room += wanted;
                        shared = std::max(shared, wanted / share);
                    };
                    add_pane(panes[0], ratio, split.minFirst * mFrame.scale);
                    add_pane(panes[1], 1.0f - ratio, split.minSecond * mFrame.scale);
                    return std::max(room, shared) + split.divider * mFrame.scale;
                }

                /*---------------------------------------------------------------------------*/
                // Placing

                void set_edges(usize index, i32 axis, f32 from, f32 to) noexcept {
                    math::rect &rect = mElements[index].rect;
                    rect.min[axis] = from;
                    rect.max[axis] = to;
                }

                void place_anchored(usize index, i32 axis) noexcept {
                    const program_node &node = mNodes[index];
                    const element &placed = mElements[index];
                    const math::rect &around =
                      node.parent == PROGRAM_NONE ? mFrame.root : mElements[node.parent].inner;
                    const math::rect &parent = bleeds(mNodes, node) ? mFrame.surface : around;
                    const axis_rule rule = axis_rule_of(
                      placement_of(node, axis),
                      axis == 0 ? placed.anchorX : placed.anchorY,
                      axis == 0 ? placed.anchorEndX : placed.anchorEndY
                    );
                    const axis_span within = {.start = parent.min[axis], .size = parent.max[axis] - parent.min[axis]};
                    const f32 pivot = node.pivot[static_cast<usize>(axis)];
                    const axis_span span = arrange_axis(rule, within, pivot, mFrame.scale, placed.measure[axis]);
                    set_edges(index, axis, span.start, span.start + span.size);
                }

                // The content rectangle: the element's less its padding, and in a safe area less what the context's
                // insets cover of it. A padding larger than the element leaves nothing, at the place where it ends.
                void inset(usize index, i32 axis) noexcept {
                    const program_node &node = mNodes[index];
                    element &placed = mElements[index];
                    f32 from = placed.rect.min[axis];
                    f32 to = placed.rect.max[axis];
                    if (node.container.kind == container_kind::SAFE_AREA) {
                        const insets &safe = mFrame.safeArea;
                        from = std::max(from, mFrame.surface.min[axis] + (axis == 0 ? safe.left : safe.top));
                        to = std::min(to, mFrame.surface.max[axis] - (axis == 0 ? safe.right : safe.bottom));
                        from = std::min(from, placed.rect.max[axis]);
                        to = std::max(to, from);
                    }
                    const f32 start = std::min(from + padding_before(node, axis), to);
                    placed.inner.min[axis] = start;
                    placed.inner.max[axis] = std::max(to - padding_after(node, axis), start);
                }

                void place_children(usize index, i32 axis) {
                    const container_layout &container = mNodes[index].container;
                    const math::rect &inner = mElements[index].inner;
                    const layout_box box = {.from = inner.min[axis], .to = inner.max[axis]};
                    for (u16 child = mNodes[index].firstChild; child != PROGRAM_NONE;
                         child = mNodes[child].nextSibling) {
                        set_edges(child, axis, box.from, box.from);       // what a hidden one keeps
                    }
                    const std::span<const u16> children = shown_children(index);
                    const f32 gap = container.gap * mFrame.scale;
                    const bool along = runs_along_an_axis(container.kind) && runs_along(container, axis);
                    if (container.kind == container_kind::WRAP) {
                        place_lines(index, children, axis, box, gap);
                    } else if (along) {
                        place_row(children, axis, box, gap, container.justify, false);
                    } else if (container.kind == container_kind::GRID) {
                        place_grid(index, children, axis, box, gap);
                    } else if (container.kind == container_kind::SPLIT && children.size() == 2 &&
                               runs_along(container, axis)) {
                        place_panes(container, mElements[index].splitRatio, children, axis, box);
                    } else {
                        for (const u16 child : children) {
                            place_in(child, axis, box.from, box.to);
                        }
                    }
                }

                // One child in a box of its own: a cell, a line's height, a pane, the whole container. Its margins come
                // off the box; STRETCH and FILL take what is left, another alignment places the child's own size. A box
                // is its two edges, so that children in boxes that touch have one edge and no seam between them. One as
                // large as its box, but for rounding, has both edges, and one at the END has the end.
                void place_in(u16 child, i32 axis, f32 from, f32 to) noexcept {
                    const program_node &node = mNodes[child];
                    const axis_placement &placement = placement_of(node, axis);
                    const f32 start = from + margin_before(child, axis);
                    const f32 end = std::max(to - margin_after(child, axis), start);
                    const f32 room = end - start;
                    const child_align align =
                      placement.align == child_align::INHERIT ? mNodes[node.parent].container.alignItems
                                                              : placement.align;
                    const bool fills = placement.size == axis_placement::size_mode::FILL ||
                      (placement.size == axis_placement::size_mode::FIT && align == child_align::STRETCH);
                    const f32 size = fills ? clamped(room, placement) : mElements[child].measure[axis];
                    if (std::abs(size - room) <= LAYOUT_ROW_SLACK) {
                        set_edges(child, axis, start, end);
                        return;
                    }
                    if (align == child_align::END) {
                        set_edges(child, axis, end - size, end);
                        return;
                    }
                    const f32 lead = align == child_align::CENTRE ? (room - size) * 0.5f : 0.0f;
                    set_edges(child, axis, start + lead, start + lead + size);
                }

                // Children one after another, on a wrap's line where 'onLine'. What they leave goes to the FILL ones,
                // else where 'justify' says; when they need more than there is, the row starts at its start whatever
                // 'justify' says. With no gap, a child starts at the very sum the one before it ended at.
                void place_row(
                  std::span<const u16> children,
                  i32 axis,
                  const layout_box &box,
                  f32 gap,
                  container_justify justify,
                  bool onLine
                ) {
                    mScratch.items.clear();
                    for (const u16 child : children) {
                        mScratch.items.push_back(item_of(child, axis, onLine));
                    }
                    mScratch.spans.assign(children.size(), {});
                    const axis_span room = {.start = box.from, .size = box.to - box.from};
                    const f32 left = std::max(arrange_axis(mScratch.items, {.gap = gap}, room, mScratch.spans), 0.0f);
                    f32 lead = 0.0f;
                    f32 between = 0.0f;
                    if (justify == container_justify::CENTRE) {
                        lead = left * 0.5f;
                    } else if (justify == container_justify::END) {
                        lead = left;
                    } else if (justify == container_justify::SPACE_BETWEEN && children.size() > 1) {
                        between = left / static_cast<f32>(children.size() - 1);
                    }
                    f32 cursor = box.from + lead;
                    for (usize at = 0; at < children.size(); ++at) {
                        const f32 size = mScratch.spans[at].size;
                        const f32 start = cursor + margin_before(children[at], axis);
                        const bool last = at + 1 == children.size();
                        const f32 to = last ? layout_last_end(cursor + size, box.to) : cursor + size;
                        set_edges(children[at], axis, start, std::max(to - margin_after(children[at], axis), start));
                        cursor += size + gap + between;
                    }
                }

                void place_lines(
                  usize index,
                  std::span<const u16> children,
                  i32 axis,
                  const layout_box &box,
                  f32 gap
                ) {
                    const f32 width = mElements[index].inner.width();
                    f32 top = box.from;
                    for (std::span<const u16> rest = children; !rest.empty();) {
                        const std::span<const u16> line = rest.first(wrap_line(rest, width, gap));
                        rest = rest.subspan(line.size());
                        if (axis == 0) {
                            place_row(line, axis, box, gap, container_justify::START, true);
                            continue;
                        }
                        const f32 height = most_asked(line, axis);
                        const f32 bottom = rest.empty() ? layout_last_end(top + height, box.to) : top + height;
                        for (const u16 child : line) {
                            place_in(child, axis, top, bottom);
                        }
                        top += height + gap;
                    }
                }

                void place_grid(
                  usize index,
                  std::span<const u16> children,
                  i32 axis,
                  const layout_box &box,
                  f32 gap
                ) noexcept {
                    const container_layout &grid = mNodes[index].container;
                    const usize columns = grid_columns(index, children.size());
                    const f32 count = static_cast<f32>(columns);
                    const f32 room = box.to - box.from - gap * (count - 1.0f);
                    const f32 width = grid.columns > 0 ? std::max(room / count, 0.0f)
                                                       : grid.cellSize[0] * mFrame.scale;
                    f32 top = box.from;
                    for (usize first = 0; first < children.size(); first += columns) {
                        const std::span<const u16> row = row_at(children, first, columns);
                        const f32 height = grid_row(grid, row);
                        const bool lastRow = first + columns >= children.size();
                        const f32 bottom = lastRow ? layout_last_end(top + height, box.to) : top + height;
                        for (usize column = 0; column < row.size(); ++column) {
                            if (axis == 1) {
                                place_in(row[column], axis, top, bottom);
                                continue;
                            }
                            // The sum the next cell starts at, less the gap.
                            const f32 step = width + gap;
                            const f32 end = box.from + step * static_cast<f32>(column + 1) - gap;
                            const f32 right = column + 1 == columns ? layout_last_end(end, box.to) : end;
                            place_in(row[column], axis, box.from + step * static_cast<f32>(column), right);
                        }
                        top += height + gap;
                    }
                }

                // The first pane takes its share between the two minimums, and its own minimum when both do not fit.
                void place_panes(
                  const container_layout &split,
                  f32 ratio,
                  std::span<const u16> panes,
                  i32 axis,
                  const layout_box &box
                ) noexcept {
                    const f32 divider = split.divider * mFrame.scale;
                    const f32 room = std::max(box.to - box.from - divider, 0.0f);
                    const f32 wanted = std::min(ratio * room, room - split.minSecond * mFrame.scale);
                    const f32 first = std::min(std::max(wanted, split.minFirst * mFrame.scale), room);
                    const f32 end = box.from + first;
                    place_in(panes[0], axis, box.from, end);
                    place_in(panes[1], axis, end + divider, std::max(box.to, end + divider));
                }
        };
    }

    bool layout_tree(element_tree &tree, const layout_frame &frame, const layout_services &services) {
        if (!tree.needs_layout(frame.surface, frame.scale, frame.safeArea)) {
            return false;
        }
        const std::span<element> elements = tree.elements();
        const bool rescaled = tree.laid_out_scale() != frame.scale;
        bool awaitingImages = false;
        for (usize index = 0; index < elements.size(); ++index) {
            element &each = elements[index];
            const std::span<const program_node> nodes = tree.program()->nodes;
            const bool asks = layout_asks_content(nodes, nodes[index], each);
            if (asks || layout_is_sliced(nodes[index])) {
                // Only a size waits for an image: a sliced one is drawn whole until its load invalidates the measure.
                const bool known = layout_measure_content(each, nodes[index], frame.scale, rescaled, services);
                awaitingImages = awaitingImages || (asks && !known);
            }
        }
        // The widths first: the lines of a wrap and the rows of a grid follow the width their container was given.
        layout_pass pass(tree, frame);
        for (i32 axis = 0; axis < 2; ++axis) {
            pass.measure(axis);
            pass.arrange(axis);
        }
        tree.finish_layout(frame.surface, pass.root(), frame.scale, frame.safeArea, awaitingImages);
        return true;
    }
}
