#include "conjure/ui/layout_axis.h"
#include "ui/layout.h"

#include "conjure/text/text_layout.h"

#include <algorithm>
#include <limits>
#include <optional>
#include <span>

namespace conjure::ui {

    namespace {

        f32 layout_clamp_unit(f32 fraction) noexcept {
            return std::clamp(fraction, 0.0f, 1.0f);
        }

        // A size clamped to [sizeMin, sizeMax] in pixels; a maximum below the minimum gives the minimum.
        f32 layout_clamp_size(f32 size, const axis_rule &rule, f32 scale) noexcept {
            const f32 low = std::max(rule.sizeMin * scale, 0.0f);
            const f32 high = rule.sizeMax >= std::numeric_limits<f32>::max() ? std::numeric_limits<f32>::infinity()
                                                                            : rule.sizeMax * scale;
            return std::max(low, std::min(std::max(size, 0.0f), high));
        }
    }

    axis_span arrange_axis(const axis_rule &rule, axis_span parent, f32 pivot, f32 scale, f32 contentSize) noexcept {
        if (rule.mode == axis_mode::POINT) {
            const f32 natural = rule.size == axis_size::FIXED ? rule.sizeValue * scale : contentSize;
            const f32 size = layout_clamp_size(natural, rule, scale);
            const f32 anchorPoint = parent.start + layout_clamp_unit(rule.anchor) * parent.size + rule.position * scale;
            return axis_span{.start = anchorPoint - pivot * size, .size = size};
        }

        const f32 startFraction = layout_clamp_unit(rule.anchor);
        const f32 endFraction = std::clamp(rule.anchorEnd, startFraction, 1.0f);
        if (endFraction <= startFraction) {
            return axis_span{.start = parent.start + startFraction * parent.size, .size = 0.0f};
        }
        const f32 from = parent.start + startFraction * parent.size + rule.insetStart * scale;
        const f32 to = parent.start + endFraction * parent.size - rule.insetEnd * scale;
        const f32 natural = std::max(to - from, 0.0f);
        const f32 size = layout_clamp_size(natural, rule, scale);
        return axis_span{.start = from + pivot * (natural - size), .size = size};
    }
}

namespace conjure::ui::detail {

    axis_rule axis_rule_of(const axis_placement &placement, f32 boundEnd) noexcept {
        axis_rule rule = {};
        rule.mode = placement.placement == axis_placement::mode::POINT ? axis_mode::POINT : axis_mode::STRETCH;
        rule.size = placement.size == axis_placement::size_mode::FIXED ? axis_size::FIXED : axis_size::FIT;
        rule.anchor = placement.anchor;
        rule.anchorEnd = boundEnd;
        rule.position = placement.position;
        rule.insetStart = placement.insetStart;
        rule.insetEnd = placement.insetEnd;
        rule.sizeValue = placement.sizeValue;
        rule.sizeMin = placement.sizeMin;
        rule.sizeMax = placement.sizeMax;
        return rule;
    }

    bool layout_tree(element_tree &tree, const layout_frame &frame, const layout_services &services) {
        if (!tree.needs_layout(frame.surface, frame.scale)) {
            return false;
        }
        const ui_program *program = tree.program();
        const std::span<element> elements = tree.elements();
        const bool rescaled = tree.laid_out_scale() != frame.scale;
        bool awaitingImages = false;

        for (usize index = 0; index < elements.size(); ++index) {
            const program_node &node = program->nodes[index];
            element &placed = elements[index];
            const axis_rule xRule = axis_rule_of(node.x, placed.anchorEndX);
            const axis_rule yRule = axis_rule_of(node.y, placed.anchorEndY);
            const bool fits = (xRule.mode == axis_mode::POINT && xRule.size == axis_size::FIT) ||
              (yRule.mode == axis_mode::POINT && yRule.size == axis_size::FIT);

            // A label whose measure came from another family than the one it resolves to (a family that finished
            // loading) measures again.
            const text::font_family *family = nullptr;
            if (fits && placed.type == node_type::LABEL) {
                family = &resolve_family(services.text.fonts, placed.font);
            }
            const bool refamilied = family != nullptr && family->identity() != placed.measuredFamily;

            if (fits && (!placed.contentValid || rescaled || refamilied)) {
                placed.content = math::vec2(0.0f);
                placed.contentValid = true;
                if (family != nullptr) {
                    placed.content = measure_label(placed, node, frame.scale, services.text.layouts, *family);
                    placed.measuredFamily = family->identity();
                } else if (placed.type == node_type::IMAGE) {
                    const std::optional<math::vec2> measured = measure_image(placed, services.images, frame.scale);
                    placed.content = measured.value_or(math::vec2(0.0f));
                    placed.contentValid = measured.has_value();
                }
            }
            awaitingImages = awaitingImages || (fits && !placed.contentValid);

            const math::rect parent = node.parent == PROGRAM_NONE ? frame.surface : elements[node.parent].rect;
            const axis_span x = arrange_axis(
              xRule,
              {.start = parent.min.x, .size = parent.width()},
              node.pivot[0],
              frame.scale,
              placed.content.x
            );
            const axis_span y = arrange_axis(
              yRule,
              {.start = parent.min.y, .size = parent.height()},
              node.pivot[1],
              frame.scale,
              placed.content.y
            );
            placed.rect = math::rect::from_position_size({x.start, y.start}, {x.size, y.size});
        }
        tree.finish_layout(frame.surface, frame.scale, awaitingImages);
        return true;
    }
}
