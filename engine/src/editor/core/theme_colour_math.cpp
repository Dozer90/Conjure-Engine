#include "editor/core/theme_colour_math.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>

namespace conjure::editor::colour_math {

    namespace {
        // sRGB (IEC 61966-2-1) linear RGB to CIE XYZ, rows X, Y, Z; the Y row is the WCAG luminance weighting.
        constexpr std::array<f64, 3> RGB_TO_X = {0.4124564, 0.3575761, 0.1804375};
        constexpr std::array<f64, 3> RGB_TO_Y = {0.2126729, 0.7151522, 0.0721750};
        constexpr std::array<f64, 3> RGB_TO_Z = {0.0193339, 0.1191920, 0.9503041};

        // The weights WCAG 2 writes for relative luminance (the Y row rounded to four places).
        constexpr f64 LUMINANCE_RED = 0.2126;
        constexpr f64 LUMINANCE_GREEN = 0.7152;
        constexpr f64 LUMINANCE_BLUE = 0.0722;

        // The D65 reference white of CIELAB.
        constexpr f64 WHITE_X = 0.95047;
        constexpr f64 WHITE_Y = 1.0;
        constexpr f64 WHITE_Z = 1.08883;

        // The exact CIE constants of the CIELAB function (rather than the rounded 0.008856 and 903.3).
        constexpr f64 LAB_EPSILON = 216.0 / 24389.0;
        constexpr f64 LAB_KAPPA = 24389.0 / 27.0;

        // 25^7, the chroma constant of CIEDE2000.
        constexpr f64 TWENTY_FIVE_TO_THE_SEVENTH = 6103515625.0;

        [[nodiscard]] f64 radians(f64 angleDegrees) noexcept {
            return angleDegrees * std::numbers::pi / 180.0;
        }

        [[nodiscard]] f64 degrees(f64 angleRadians) noexcept {
            return angleRadians * 180.0 / std::numbers::pi;
        }

        [[nodiscard]] f64 channel(u8 value) noexcept {
            return static_cast<f64>(value) / 255.0;
        }

        /// <summary>
        /// The CIELAB companding function f(t) of one normalised XYZ component.
        /// </summary>
        [[nodiscard]] f64 lab_function(f64 ratio) noexcept {
            if (ratio > LAB_EPSILON) {
                return std::cbrt(ratio);
            }
            return (LAB_KAPPA * ratio + 16.0) / 116.0;
        }

        /// <summary>
        /// The hue angle h' in degrees, 0 to 360; 0 for a colour without chroma (atan2(0, 0) is 0).
        /// </summary>
        [[nodiscard]] f64 hue_degrees(f64 b, f64 aPrime) noexcept {
            const f64 hue = degrees(std::atan2(b, aPrime));
            return hue < 0.0 ? hue + 360.0 : hue;
        }

        /// <summary>
        /// sqrt(C^7 / (C^7 + 25^7)), the chroma weighting of G and R_C.
        /// </summary>
        [[nodiscard]] f64 chroma_weight(f64 chroma) noexcept {
            const f64 seventh = std::pow(chroma, 7.0);
            return std::sqrt(seventh / (seventh + TWENTY_FIVE_TO_THE_SEVENTH));
        }
    }

    f64 srgb_to_linear(f64 encoded) noexcept {
        if (encoded <= 0.04045) {
            return encoded / 12.92;
        }
        return std::pow((encoded + 0.055) / 1.055, 2.4);
    }

    f64 relative_luminance(const theme_colour &colour) noexcept {
        return LUMINANCE_RED * srgb_to_linear(channel(colour.r)) +
          LUMINANCE_GREEN * srgb_to_linear(channel(colour.g)) +
          LUMINANCE_BLUE * srgb_to_linear(channel(colour.b));
    }

    f64 contrast_ratio(const theme_colour &first, const theme_colour &second) noexcept {
        const f64 firstLuminance = relative_luminance(first);
        const f64 secondLuminance = relative_luminance(second);
        const f64 lighter = std::max(firstLuminance, secondLuminance);
        const f64 darker = std::min(firstLuminance, secondLuminance);
        return (lighter + 0.05) / (darker + 0.05);
    }

    cielab to_cielab(const theme_colour &colour) noexcept {
        const f64 red = srgb_to_linear(channel(colour.r));
        const f64 green = srgb_to_linear(channel(colour.g));
        const f64 blue = srgb_to_linear(channel(colour.b));
        const f64 x = RGB_TO_X[0] * red + RGB_TO_X[1] * green + RGB_TO_X[2] * blue;
        const f64 y = RGB_TO_Y[0] * red + RGB_TO_Y[1] * green + RGB_TO_Y[2] * blue;
        const f64 z = RGB_TO_Z[0] * red + RGB_TO_Z[1] * green + RGB_TO_Z[2] * blue;

        const f64 fx = lab_function(x / WHITE_X);
        const f64 fy = lab_function(y / WHITE_Y);
        const f64 fz = lab_function(z / WHITE_Z);
        cielab lab = {};
        lab.lightness = 116.0 * fy - 16.0;
        lab.a = 500.0 * (fx - fy);
        lab.b = 200.0 * (fy - fz);
        return lab;
    }

    f64 ciede2000(const cielab &first, const cielab &second) noexcept {
        // Sharma, Wu and Dalal (2005), equations 2 to 22; "prime" marks the values of the adjusted a* axis.
        // Steps 1 and 2: the adjusted chroma and hue of each colour.
        const f64 chromaMean = (std::hypot(first.a, first.b) + std::hypot(second.a, second.b)) / 2.0;
        const f64 axisScale = 1.0 + 0.5 * (1.0 - chroma_weight(chromaMean));
        const f64 firstAPrime = axisScale * first.a;
        const f64 secondAPrime = axisScale * second.a;
        const f64 firstChroma = std::hypot(firstAPrime, first.b);
        const f64 secondChroma = std::hypot(secondAPrime, second.b);
        const f64 firstHue = hue_degrees(first.b, firstAPrime);
        const f64 secondHue = hue_degrees(second.b, secondAPrime);
        const bool achromatic = firstChroma * secondChroma == 0.0;

        // The differences in lightness, chroma and hue.
        const f64 lightnessDelta = second.lightness - first.lightness;
        const f64 chromaDelta = secondChroma - firstChroma;
        f64 hueAngleDelta = 0.0;
        if (!achromatic) {
            hueAngleDelta = secondHue - firstHue;
            if (hueAngleDelta > 180.0) {
                hueAngleDelta -= 360.0;
            } else if (hueAngleDelta < -180.0) {
                hueAngleDelta += 360.0;
            }
        }
        const f64 hueDelta = 2.0 * std::sqrt(firstChroma * secondChroma) * std::sin(radians(hueAngleDelta / 2.0));

        // Step 3: the means, with the hue mean taken the short way round the circle.
        const f64 lightnessMean = (first.lightness + second.lightness) / 2.0;
        const f64 chromaPrimeMean = (firstChroma + secondChroma) / 2.0;
        f64 hueMean = firstHue + secondHue;
        if (!achromatic) {
            if (std::abs(firstHue - secondHue) <= 180.0) {
                hueMean = (firstHue + secondHue) / 2.0;
            } else if (firstHue + secondHue < 360.0) {
                hueMean = (firstHue + secondHue + 360.0) / 2.0;
            } else {
                hueMean = (firstHue + secondHue - 360.0) / 2.0;
            }
        }

        // The weighting functions and the rotation term of the blue region.
        const f64 hueWeighting = 1.0 - 0.17 * std::cos(radians(hueMean - 30.0)) +
          0.24 * std::cos(radians(2.0 * hueMean)) +
          0.32 * std::cos(radians(3.0 * hueMean + 6.0)) -
          0.20 * std::cos(radians(4.0 * hueMean - 63.0));
        const f64 rotationAngle = 30.0 * std::exp(-std::pow((hueMean - 275.0) / 25.0, 2.0));
        const f64 lightnessOffset = std::pow(lightnessMean - 50.0, 2.0);
        const f64 lightnessScale = 1.0 + 0.015 * lightnessOffset / std::sqrt(20.0 + lightnessOffset);
        const f64 chromaScale = 1.0 + 0.045 * chromaPrimeMean;
        const f64 hueScale = 1.0 + 0.015 * chromaPrimeMean * hueWeighting;
        const f64 rotation = -std::sin(radians(2.0 * rotationAngle)) * 2.0 * chroma_weight(chromaPrimeMean);

        const f64 lightnessTerm = lightnessDelta / lightnessScale;
        const f64 chromaTerm = chromaDelta / chromaScale;
        const f64 hueTerm = hueDelta / hueScale;
        return std::sqrt(
          lightnessTerm * lightnessTerm + chromaTerm * chromaTerm + hueTerm * hueTerm + rotation * chromaTerm * hueTerm
        );
    }
}
