#pragma once

#include "conjure/editor/theme.h"

#include "conjure/core/types.h"

#include <algorithm>
#include <cmath>

// The colour science behind the theme rules (docs/design/04_editor.md 3.15), for opaque display-referred sRGB colours:
//
// - the sRGB transfer function of IEC 61966-2-1 (linear below 0.04045). WCAG 2 quotes 0.03928 for the same knee; no
//   8-bit channel value lies between the two (10/255 = 0.0392, 11/255 = 0.0431), so both give identical results here;
// - WCAG 2 relative luminance (0.2126 R + 0.7152 G + 0.0722 B of the linear channels) and contrast ratio
//   (L1 + 0.05) / (L2 + 0.05), from 1 to 21;
// - CIE XYZ through the sRGB matrix and CIELAB relative to the D65 white (0.95047, 1, 1.08883), with the exact
//   CIE constants epsilon = 216/24389 and kappa = 24389/27;
// - CIEDE2000 colour difference with kL = kC = kH = 1, as Sharma, Wu and Dalal (2005) specify it, including their
//   conventions for a zero chroma and for hue means across 0 degrees.
//
// Alpha is ignored: validate_theme only hands these functions colours it has checked to be opaque.
//
// pull_back_mix is the one rule behind every derived colour that must keep a measure (a contrast, a difference) while
// it moves: readable_mix, the derived optional roles and the widget kit's derived tokens (kit/tokens.cpp).

namespace conjure::editor::colour_math {

    /// <summary>
    /// A colour in CIELAB (D65): lightness L* from 0 to 100, a* green to red, b* blue to yellow.
    /// </summary>
    struct cielab {
        f64 lightness = 0.0;
        f64 a = 0.0;
        f64 b = 0.0;
    };

    /// <summary>
    /// The linear value of one sRGB-encoded channel in 0..1.
    /// </summary>
    [[nodiscard]] f64 srgb_to_linear(f64 encoded) noexcept;

    /// <summary>
    /// WCAG 2 relative luminance, 0 (black) to 1 (white).
    /// </summary>
    [[nodiscard]] f64 relative_luminance(const theme_colour &colour) noexcept;

    /// <summary>
    /// WCAG 2 contrast ratio of two colours, 1 (equal luminance) to 21 (black on white); symmetric.
    /// </summary>
    [[nodiscard]] f64 contrast_ratio(const theme_colour &first, const theme_colour &second) noexcept;

    /// <summary>
    /// The colour in CIELAB relative to the D65 white.
    /// </summary>
    [[nodiscard]] cielab to_cielab(const theme_colour &colour) noexcept;

    /// <summary>
    /// The CIEDE2000 difference of two CIELAB colours (kL = kC = kH = 1); symmetric, 0 for equal colours.
    /// </summary>
    [[nodiscard]] f64 ciede2000(const cielab &first, const cielab &second) noexcept;

    /// <summary>
    /// 'from' moved towards 'to' by 'amount' (clamped to 0 to 1; not finite counts as 0) when 'measure' of the result
    /// reaches 'minimum'; otherwise by the largest of the amounts amount * k / READABLE_MIX_STEPS (k counting down to
    /// 0) at which it does, and when none does, by the one of them that measures highest (the largest such amount).
    /// </summary>
    template <typename MeasureFunction>
    [[nodiscard]] theme_colour pull_back_mix(
      const theme_colour &from,
      const theme_colour &to,
      f32 amount,
      f64 minimum,
      const MeasureFunction &measure
    ) noexcept {
        const f32 fraction = std::isfinite(amount) ? std::clamp(amount, 0.0f, 1.0f) : 0.0f;
        theme_colour best = from;
        f64 bestValue = -1.0;
        for (i32 step = static_cast<i32>(READABLE_MIX_STEPS); step >= 0; --step) {
            const f32 tried = fraction * static_cast<f32>(step) / static_cast<f32>(READABLE_MIX_STEPS);
            const theme_colour mixed = mix_theme_colours(from, to, tried);
            const f64 value = measure(mixed);
            if (value >= minimum) {
                return mixed;
            }
            if (value > bestValue) {
                best = mixed;
                bestValue = value;
            }
        }
        return best;
    }
}
