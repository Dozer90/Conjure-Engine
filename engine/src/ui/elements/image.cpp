#include "ui/elements/elements.h"
#include "ui/paint.h"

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

    void paint_image(const element &image, const math::rect &rect, draw_writer &out) {
        const u32 tint = pack_display_colour(image.colour);
        if ((tint >> 24) == 0) {
            return;
        }
        if (image.image.is_null()) {
            out.solid(rect, tint);
            return;
        }
        const math::rect wholeTexture = {.min = math::vec2(0.0f), .max = math::vec2(1.0f)};
        out.quad(rect, wholeTexture, tint, draw_material::IMAGE, image.image);
    }
}
