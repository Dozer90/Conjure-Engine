#include "conjure/ui/layout_axis.h"

#include "layout_solver.h"

#include "conjure/core/assert.h"

#include <algorithm>
#include <cmath>
#include <limits>

// The one-axis arithmetic of layout (docs/design/19_ui_system.md 11.1, 11.2): an anchored axis, and a row of items the
// game's containers and the editor's widgets both place.

namespace conjure::ui {

    namespace {

        f32 solver_unit(f32 fraction) noexcept {
            return std::clamp(fraction, 0.0f, 1.0f);
        }

        // The size an item has before the free space is shared.
        f32 solver_least(const axis_item &item) noexcept {
            const f32 wanted = item.size == axis_size::FILL ? 0.0f : item.value;
            return detail::clamp_axis_size(wanted, item.sizeMin, item.sizeMax, 1.0f);
        }

        // Whether an item of this size still takes a share.
        bool solver_grows(const axis_item &item, f32 size) noexcept {
            return item.size == axis_size::FILL && size < item.sizeMax;
        }

        // An item's share of 'free' by weight. A product past the largest f32 is taken the other way round.
        f32 solver_share(f32 free, f32 weight, f32 total) noexcept {
            const f32 product = free * weight;
            return std::isfinite(product) ? product / total : free * (weight / total);
        }

        f32 solver_weight(std::span<const axis_item> items, std::span<const axis_span> placed) noexcept {
            f32 weight = 0.0f;
            for (usize index = 0; index < items.size(); ++index) {
                weight += solver_grows(items[index], placed[index].size) ? items[index].weight : 0.0f;
            }
            return weight;
        }
    }

    f32 detail::clamp_axis_size(f32 size, f32 sizeMin, f32 sizeMax, f32 scale) noexcept {
        const f32 low = std::max(sizeMin * scale, 0.0f);
        const f32 high =
          sizeMax >= std::numeric_limits<f32>::max() ? std::numeric_limits<f32>::infinity() : sizeMax * scale;
        return std::max(low, std::min(std::max(size, 0.0f), high));
    }

    axis_span arrange_axis(const axis_rule &rule, axis_span parent, f32 pivot, f32 scale, f32 contentSize) noexcept {
        if (rule.mode == axis_mode::POINT) {
            const f32 natural = rule.size == axis_size::FIXED ? rule.sizeValue * scale : contentSize;
            const f32 size = detail::clamp_axis_size(natural, rule.sizeMin, rule.sizeMax, scale);
            const f32 anchorPoint = parent.start + solver_unit(rule.anchor) * parent.size + rule.position * scale;
            return axis_span{.start = anchorPoint - pivot * size, .size = size};
        }

        const f32 startFraction = solver_unit(rule.anchor);
        const f32 endFraction = std::clamp(rule.anchorEnd, startFraction, 1.0f);
        if (endFraction <= startFraction) {
            return axis_span{.start = parent.start + startFraction * parent.size, .size = 0.0f};
        }
        const f32 from = parent.start + startFraction * parent.size + rule.insetStart * scale;
        const f32 to = parent.start + endFraction * parent.size - rule.insetEnd * scale;
        const f32 natural = std::max(to - from, 0.0f);
        const f32 size = detail::clamp_axis_size(natural, rule.sizeMin, rule.sizeMax, scale);
        return axis_span{.start = from + pivot * (natural - size), .size = size};
    }

    f32 measure_axis(std::span<const axis_item> items, const axis_row &row) noexcept {
        f32 total = row.paddingStart + row.paddingEnd;
        for (const axis_item &item : items) {
            total += solver_least(item);
        }
        if (items.size() > 1) {
            total += row.gap * static_cast<f32>(items.size() - 1);
        }
        return total;
    }

    f32 arrange_axis(
      std::span<const axis_item> items,
      const axis_row &row,
      axis_span parent,
      std::span<axis_span> placed
    ) noexcept {
        const f32 free = parent.size - measure_axis(items, row);
        CONJURE_ASSERT(placed.size() >= items.size(), "{} spans for {} items", placed.size(), items.size());
        if (placed.size() < items.size()) {
            return free;
        }
        for (usize index = 0; index < items.size(); ++index) {
            placed[index].size = solver_least(items[index]);
        }

        f32 left = free;
        f32 weight = left > 0.0f ? solver_weight(items, placed) : 0.0f;
        // An item whose share passes its maximum stops there, and the others share again what it leaves.
        for (bool stopped = weight > 0.0f; stopped;) {
            stopped = false;
            const f32 shared = left;
            for (usize index = 0; index < items.size(); ++index) {
                f32 &size = placed[index].size;
                const axis_item &item = items[index];
                if (solver_grows(item, size) && size + solver_share(shared, item.weight, weight) >= item.sizeMax) {
                    left = std::max(left - (item.sizeMax - size), 0.0f);
                    size = item.sizeMax;
                    stopped = true;
                }
            }
            if (stopped) {
                weight = solver_weight(items, placed);
                stopped = weight > 0.0f;
            }
        }

        f32 cursor = parent.start + row.paddingStart;
        for (usize index = 0; index < items.size(); ++index) {
            f32 &size = placed[index].size;
            if (weight > 0.0f && solver_grows(items[index], size)) {
                size += solver_share(left, items[index].weight, weight);
            }
            placed[index].start = cursor;
            cursor += size + row.gap;
        }
        return weight > 0.0f ? 0.0f : left;
    }
}
