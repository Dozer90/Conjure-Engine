#include "renderer/display_encoding.h"
#include "renderer/import/mip_generator.h"

#include <cmath>

using namespace conjure;
using namespace conjure::renderer;

namespace {

    [[nodiscard]] f32 unit_channel(f32 value) noexcept {
        if (std::isnan(value)) {
            return 0.0f;
        }
        return math::saturate(value);
    }
}

bool conjure::renderer::texture_samples_linear(nvrhi::Format texture) noexcept {
    const nvrhi::FormatInfo &info = nvrhi::getFormatInfo(texture);
    return info.isSRGB || info.kind == nvrhi::FormatKind::Float;
}

math::vec4 conjure::renderer::display_clear_value(
  const math::vec4 &displayColour,
  rhi::texture_format target
) noexcept {
    const math::vec4 display = math::vec4(
      unit_channel(displayColour.x),
      unit_channel(displayColour.y),
      unit_channel(displayColour.z),
      unit_channel(displayColour.w)
    );
    if (shader_encodes_srgb(target)) {
        return display;
    }
    return math::vec4(
      detail::srgb_to_linear(display.x),
      detail::srgb_to_linear(display.y),
      detail::srgb_to_linear(display.z),
      display.w
    );
}
