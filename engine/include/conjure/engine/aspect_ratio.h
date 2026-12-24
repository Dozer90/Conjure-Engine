#pragma once

#include "conjure/core/api.h"
#include "conjure/core/math.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"

#include <string>
#include <string_view>

// The shape a project gives its game's picture (project.json "window.aspect_ratio"). FILL, the default, is a picture as
// large as the surface that shows it; a ratio is the largest picture of that shape, centred, with black bars beside it
// or above and below it. The exported game, the editor's Game view and screenshots of the game all frame it with
// framed_picture, so the three show the same.

namespace conjure::engine {

    /// <summary>
    /// A picture's width to its height, 16:9 as {16, 9}. The default, {0, 0}, fills whatever shows the picture.
    /// </summary>
    struct aspect_ratio {
        // The largest number of a ratio, so that one of any two sizes stays exact in framed_picture.
        static constexpr u32 MAX_SIDE = 10000;

        u32 width = 0;
        u32 height = 0;

        /// <summary>
        /// True when the picture fills its surface, whatever shape that has.
        /// </summary>
        [[nodiscard]] constexpr bool fills() const noexcept {
            return width == 0 || height == 0;
        }

        /// <summary>
        /// width / height; 0 for one that fills.
        /// </summary>
        [[nodiscard]] constexpr f32 value() const noexcept {
            return fills() ? 0.0f : static_cast<f32>(width) / static_cast<f32>(height);
        }

        [[nodiscard]] bool operator==(const aspect_ratio &) const = default;
    };

    /// <summary>
    /// "fill", or the two numbers with a colon between them: "16:9".
    /// </summary>
    [[nodiscard]] CONJURE_API std::string to_string(const aspect_ratio &ratio);

    /// <summary>
    /// Reads what to_string writes: "fill", or two whole numbers from 1 to aspect_ratio::MAX_SIDE with a colon between
    /// them and nothing else. The numbers are kept as given (32:18 stays 32:18). Anything else is INVALID_ARGUMENT.
    /// </summary>
    [[nodiscard]] CONJURE_API core::result<aspect_ratio> parse_aspect_ratio(std::string_view text);

    /// <summary>
    /// Where the picture goes in a surface of 'surface' pixels: the largest rectangle of the ratio's shape, centred, in
    /// whole pixels. Its shorter fit is rounded to the nearest pixel, at least 1; a spare pixel goes to the bar on the
    /// right or below. The whole surface for a ratio that fills and where no more than one pixel would be left over; an
    /// empty rectangle for a surface without area.
    /// </summary>
    [[nodiscard]] CONJURE_API math::urect framed_picture(math::uvec2 surface, const aspect_ratio &ratio) noexcept;
}
