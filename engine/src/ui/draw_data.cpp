#include "conjure/ui/draw_data.h"

#include <algorithm>
#include <cmath>

namespace conjure::ui {

    namespace {

        // The sRGB transfer function (IEC 61966-2-1) of one linear channel in [0, 1].
        f32 draw_encode_srgb(f32 linear) noexcept {
            if (linear <= 0.0031308f) {
                return linear * 12.92f;
            }
            return 1.055f * std::pow(linear, 1.0f / 2.4f) - 0.055f;
        }

        // A channel in [0, 1] as 8 bits, rounded to nearest; NaN is 0.
        u32 draw_quantise(f32 channel) noexcept {
            const f32 clamped = std::isnan(channel) ? 0.0f : std::clamp(channel, 0.0f, 1.0f);
            return static_cast<u32>(std::lround(clamped * 255.0f));
        }

        f32 draw_clamp_unit(f32 channel) noexcept {
            return std::isnan(channel) ? 0.0f : std::clamp(channel, 0.0f, 1.0f);
        }
    }

    void draw_data::clear() noexcept {
        vertices.clear();
        indices.clear();
        commands.clear();
        effects.clear();
        viewport = {};
        target = {};
    }

    u32 pack_display_colour(math::vec4 linearColour) noexcept {
        const u32 red = draw_quantise(draw_encode_srgb(draw_clamp_unit(linearColour.x)));
        const u32 green = draw_quantise(draw_encode_srgb(draw_clamp_unit(linearColour.y)));
        const u32 blue = draw_quantise(draw_encode_srgb(draw_clamp_unit(linearColour.z)));
        const u32 alpha = draw_quantise(linearColour.w);
        return red | (green << 8) | (blue << 16) | (alpha << 24);
    }
}
