#pragma once

#include "conjure/editor/kit/layout.h"

#include "conjure/core/math.h"
#include "conjure/renderer/sprite_sheet.h"

#include <algorithm>
#include <cmath>
#include <optional>

namespace conjure::editor::ui {

    /// <summary>
    /// Where the picture lies in the window, and a cell on it.
    /// </summary>
    struct sheet_view {
        math::vec2 origin = {};
        f32 scale = 1.0f;

        [[nodiscard]] math::vec2 at(u32 x, u32 y) const noexcept {
            return math::vec2(
              std::round(origin.x + static_cast<f32>(x) * scale),
              std::round(origin.y + static_cast<f32>(y) * scale)
            );
        }

        [[nodiscard]] kit::rect cell(const renderer::sprite_grid &grid, u32 index) const noexcept {
            const u32 left = grid.margin + index % grid.columns * (grid.width + grid.spacing);
            const u32 top = grid.margin + index / grid.columns * (grid.height + grid.spacing);
            return kit::rect{at(left, top), at(left + grid.width, top + grid.height)};
        }

        /// <summary>
        /// The cell under a point of the window. None between two cells, and none on what is left over.
        /// </summary>
        [[nodiscard]] std::optional<u32> cell_at(
          const renderer::sprite_grid &grid,
          const math::vec2 &point
        ) const noexcept {
            const auto along = [&grid](f32 place, u32 size, u32 count) -> std::optional<u32> {
                const f32 inside = place - static_cast<f32>(grid.margin);
                const f32 step = static_cast<f32>(size + grid.spacing);
                if (inside < 0.0f || inside >= step * static_cast<f32>(count)) {
                    return std::nullopt;
                }
                const f32 index = std::floor(inside / step);
                if (inside - index * step >= static_cast<f32>(size)) {
                    return std::nullopt;
                }
                return static_cast<u32>(index);
            };
            const math::vec2 place = (point - origin) / scale;
            const auto column = along(place.x, grid.width, grid.columns);
            const auto row = along(place.y, grid.height, grid.rows);
            if (!column || !row) {
                return std::nullopt;
            }
            return *row * grid.columns + *column;
        }
    };

    /// <summary>
    /// Physical pixels even when the editor scales up. Keep the same texel at the centre across resizes
    /// and under the pointer across a zoom, up to the edges.
    /// </summary>
    struct picture_view {
        sheet_view image = {};
        kit::rect canvas = {};
        math::uvec2 pixels = {};
        f32 minimum = 1.0f;
        bool fitting = true;

        void fit() noexcept {
            fitting = true;
            image.scale = minimum;
            image.origin = canvas.centre() - math::vec2(pixels) * (0.5f * minimum);
        }

        void pan(math::vec2 delta) noexcept {
            fitting = false;
            const auto edge = canvas.max - math::vec2(pixels) * image.scale;
            image.origin = glm::clamp(image.origin + delta, glm::min(canvas.min, edge), glm::max(canvas.min, edge));
        }

        void resize(kit::rect area, math::uvec2 size, f32 inset) noexcept {
            const auto centre = canvas.centre();
            canvas = area;
            const math::vec2 room = glm::max(math::vec2(1.0f), area.size() - math::vec2(inset * 2.0f));
            minimum = std::min({1.0f, room.x / static_cast<f32>(size.x), room.y / static_cast<f32>(size.y)});
            const bool reset = pixels != size || fitting || image.scale < minimum;
            pixels = size;
            if (reset) {
                fit();
            } else {
                pan(canvas.centre() - centre);
            }
        }

        void zoom(f32 scale, math::vec2 at) noexcept {
            if (scale < minimum) {
                fit();
                return;
            }
            fitting = false;
            const math::vec2 texel = (at - image.origin) / image.scale;
            image.scale = std::min(scale, 32.0f);
            image.origin = at - texel * image.scale;
            pan(math::vec2(0.0f));
        }

        [[nodiscard]] std::optional<math::uvec2> pixel_at(math::vec2 point) const noexcept {
            const math::vec2 texel = (point - image.origin) / image.scale;
            if (!canvas.contains(point) || !kit::rect{{}, math::vec2(pixels)}.contains(texel)) {
                return std::nullopt;
            }
            return math::uvec2(texel);
        }
    };
}
