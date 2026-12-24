#include "conjure/engine/aspect_ratio.h"

#include "conjure/core/error.h"

#include <algorithm>
#include <charconv>
#include <format>
#include <optional>
#include <system_error>

using namespace conjure;
using namespace conjure::engine;

namespace {

    constexpr std::string_view FILL_NAME = "fill";

    [[nodiscard]] std::optional<u32> parse_side(std::string_view text) noexcept {
        u32 side = 0;
        const std::from_chars_result read = std::from_chars(text.data(), text.data() + text.size(), side);
        if (read.ec != std::errc{} || read.ptr != text.data() + text.size()) {
            return std::nullopt;
        }
        if (side == 0 || side > aspect_ratio::MAX_SIDE) {
            return std::nullopt;
        }
        return side;
    }

    /// <summary>
    /// 'length' * numerator / denominator to the nearest whole number, from 1 to 'limit'; 'limit' when no more than one
    /// pixel of it would be left over.
    /// </summary>
    [[nodiscard]] u32 fitted_length(u32 length, u32 numerator, u32 denominator, u32 limit) noexcept {
        const u64 scaled = (u64{length} * numerator + denominator / 2) / denominator;
        const u32 fitted = static_cast<u32>(std::clamp<u64>(scaled, 1, limit));
        return limit - fitted <= 1 ? limit : fitted;
    }

}

namespace conjure::engine {

    std::string to_string(const aspect_ratio &ratio) {
        return ratio.fills() ? std::string(FILL_NAME) : std::format("{}:{}", ratio.width, ratio.height);
    }

    core::result<aspect_ratio> parse_aspect_ratio(std::string_view text) {
        if (text == FILL_NAME) {
            return aspect_ratio{};
        }
        const usize colon = text.find(':');
        if (colon != std::string_view::npos) {
            const std::optional<u32> width = parse_side(text.substr(0, colon));
            const std::optional<u32> height = parse_side(text.substr(colon + 1));
            if (width.has_value() && height.has_value()) {
                return aspect_ratio{width.value(), height.value()};
            }
        }
        return core::make_error(
          core::error_code::INVALID_ARGUMENT,
          std::format(
            "'{}' is not an aspect ratio: expected \"fill\" or two whole numbers from 1 to {}, such as \"16:9\"",
            text,
            aspect_ratio::MAX_SIDE
          )
        );
    }

    math::urect framed_picture(math::uvec2 surface, const aspect_ratio &ratio) noexcept {
        if (surface.x == 0 || surface.y == 0) {
            return {};
        }
        math::uvec2 size = surface;
        if (!ratio.fills()) {
            // Whether the surface is wider or taller than the picture's shape, compared without a division.
            if (u64{surface.x} * ratio.height > u64{surface.y} * ratio.width) {
                size.x = fitted_length(surface.y, ratio.width, ratio.height, surface.x);
            } else {
                size.y = fitted_length(surface.x, ratio.height, ratio.width, surface.y);
            }
        }
        const math::uvec2 origin = (surface - size) / 2u;
        return math::urect{origin.x, origin.y, size.x, size.y};
    }
}
