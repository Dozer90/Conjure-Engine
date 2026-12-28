#include "ui/elements/elements.h"
#include "ui/paint.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>

namespace conjure::ui::detail {

    std::optional<math::vec2> measure_image(
      const element &image,
      const image_metrics_provider *images,
      f32 scale
    ) noexcept {
        if (images == nullptr || image.image.is_null()) {
            return math::vec2(0.0f);
        }
        const std::optional<image_metrics> metrics = images->find_image(image.image);
        if (!metrics.has_value()) {
            return std::nullopt;
        }
        return math::vec2(static_cast<f32>(metrics->width), static_cast<f32>(metrics->height)) * scale;
    }

    namespace {

        // The four edges of a sliced axis: where they stand on the surface, and in the texture.
        struct image_edges {
            std::array<f32, 4> at = {};
            std::array<f32, 4> uv = {0.0f, 0.0f, 1.0f, 1.0f};
        };

        // 'before' and 'after' are the insets and 'content' the image's whole size, all in pixels at the scale.
        // 'start' and 'end' are whole pixels where the element snaps, and an inset is rounded by itself, so equal
        // insets are equally wide.
        // Insets larger than the image, or than the room, shrink alike.
        image_edges image_slice(f32 start, f32 end, f32 before, f32 after, f32 content) noexcept {
            const f32 corners = before + after;
            const f32 fit = corners > end - start ? (end - start) / corners : 1.0f;
            image_edges edges = {};
            edges.at[0] = start;
            edges.at[1] = start + std::round(before * fit);
            edges.at[2] = std::max(end - std::round(after * fit), edges.at[1]);
            edges.at[3] = end;
            const f32 whole = std::max(corners, content);
            edges.uv[1] = before / whole;
            edges.uv[2] = std::max(1.0f - after / whole, edges.uv[1]);
            return edges;
        }
    }

    void paint_image(
      const element &image,
      const program_node &node,
      const math::rect &rect,
      f32 scale,
      f32 opacity,
      draw_writer &out
    ) {
        const u32 tint = fade_colour(pack_display_colour(image.colour), opacity);
        if ((tint >> 24) == 0 || rect.is_empty()) {
            return;
        }
        if (image.image.is_null()) {
            out.solid(rect, tint);
            return;
        }
        const bool sliced = node.slice != std::array<u16, 4>{} && image.contentValid && image.content.x > 0.0f &&
          image.content.y > 0.0f;
        if (!sliced) {
            const math::rect wholeTexture = {.min = math::vec2(0.0f), .max = math::vec2(1.0f)};
            out.quad(rect, wholeTexture, tint, draw_material::IMAGE, image.image);
            return;
        }
        const auto inset = [&](usize side) { return static_cast<f32>(node.slice[side]) * scale; };
        const image_edges x = image_slice(rect.min.x, rect.max.x, inset(0), inset(2), image.content.x);
        const image_edges y = image_slice(rect.min.y, rect.max.y, inset(1), inset(3), image.content.y);
        for (usize row = 0; row < 3; ++row) {
            for (usize column = 0; column < 3; ++column) {
                const math::rect part = {
                  .min = {x.at[column], y.at[row]},
                  .max = {x.at[column + 1], y.at[row + 1]},
                };
                const math::rect uv = {
                  .min = {x.uv[column], y.uv[row]},
                  .max = {x.uv[column + 1], y.uv[row + 1]},
                };
                out.quad(part, uv, tint, draw_material::IMAGE, image.image);
            }
        }
    }
}
