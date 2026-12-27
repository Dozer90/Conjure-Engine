#include "editor/kit/colour_forms.h"

#include "conjure/editor/kit/colour_picker.h"
#include "conjure/editor/kit/kit_context.h"
#include "conjure/editor/kit/paint.h"
#include "conjure/editor/kit/widget.h"
#include "editor/kit/widget_look.h"

#include "conjure/core/json/document.h"
#include "conjure/core/string_utils.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <format>
#include <limits>
#include <system_error>

namespace conjure::editor::kit::detail {

    namespace {
        constexpr std::array<std::string_view, 4> KEYS = {"x", "y", "z", "w"};
        constexpr std::array<std::string_view, 4> ORIGINAL = {"drag.r", "drag.g", "drag.b", "drag.a"};
        constexpr f64 MAX_CHANNEL = static_cast<f64>(std::numeric_limits<f32>::max());

        [[nodiscard]] u32 packed_colour(theme_colour colour, bool alpha) noexcept {
            const u32 rgb = (u32{colour.r} << 16u) | (u32{colour.g} << 8u) | u32{colour.b};
            return alpha ? (rgb << 8u) | u32{colour.a} : rgb;
        }

        void unpack_colour(u32 packed, std::span<f32> channels) noexcept {
            for (usize i = channels.size(); i > 0; --i) {
                channels[i - 1] = static_cast<f32>(packed & 0xffu) / 255.0f;
                packed >>= 8u;
            }
        }

        // The picker omits an opaque alpha in its hex. Here the number of digits follows the row's channels,
        // so the packed integer and the hex always spell the same bits.
        void format_hex(std::string &out, theme_colour colour, bool alpha) {
            std::array<char, HEX_TEXT_SIZE> buffer = {};
            out.assign(hex_text(colour, buffer));
            if (alpha && colour.a == 255) {
                out += "ff";
            }
        }

        [[nodiscard]] bool read_hex(std::string_view text, std::span<f32> channels) {
            const auto parsed = parse_theme_colour(text);
            if (!parsed.has_value()) {
                return false;
            }
            const bool alpha = text.size() == HEX_TEXT_SIZE && channels.size() == 4;
            unpack_colour(packed_colour(*parsed, alpha), channels.first(alpha ? 4 : 3));
            return true;
        }

        // V carries the intensity of a glow colour. The picker's conversions operate on unit RGB.
        [[nodiscard]] hsv_colour as_hsv(std::span<const f32> channels) noexcept {
            const f32 scale = std::max({1.0f, channels[0], channels[1], channels[2]});
            hsv_colour hsv = to_hsv(channels[0] / scale, channels[1] / scale, channels[2] / scale);
            hsv.v *= scale;
            return hsv;
        }

        void set_hsv(std::span<f32> channels, hsv_colour hsv) noexcept {
            const math::vec3 rgb = to_rgb({hsv.h, hsv.s, 1.0f});
            channels[0] = rgb.x * hsv.v;
            channels[1] = rgb.y * hsv.v;
            channels[2] = rgb.z * hsv.v;
        }

        [[nodiscard]] f64 byte_value(f32 value) noexcept {
            // Match the preview's rounding at half a byte. Extend the scale without overflowing a float.
            if (value >= 0.0f && value <= 1.0f) {
                return static_cast<f64>(std::round(value * 255.0f));
            }
            return std::round(static_cast<f64>(value) * 255.0);
        }

        // Labelled tuples keep the units unambiguous. Raw JSON arrays are the editor's Shift+copy spelling.
        [[nodiscard]] bool read_tuple(std::string_view text, std::span<f32> channels, bool hdr) {
            const usize open = text.find('(');
            const bool labelled = open != std::string_view::npos;
            const std::string_view form = labelled ? text.substr(0, open) : "rgba";
            if (labelled && (!text.ends_with(')') || (form != "rgba" && form != "rgba255" && form != "hsva"))) {
                return false;
            }
            std::string array = {};
            if (labelled) {
                array = std::format("[{}]", text.substr(open + 1, text.size() - open - 2));
                text = array;
            }
            const auto parsed = core::json::document::parse(text);
            if (!parsed.has_value()) {
                return false;
            }
            const auto values = parsed->root();
            if (!values.is_array() || (values.size() != 3 && values.size() != 4)) {
                return false;
            }
            std::array<f32, 4> converted = {};
            for (usize i = 0; i < values.size(); ++i) {
                const f64 value = values[i].as_f64();
                if (!values[i].is_number() || !std::isfinite(value)) {
                    return false;
                }
                const bool hsv = form == "hsva";
                const bool extended = hdr && (hsv ? i == 2 : i < 3);
                const f64 scale = hsv ? (i == 0 ? 360.0 : 100.0) : (form == "rgba255" ? 255.0 : 1.0);
                const f64 unit = value / scale;
                if ((!extended && (unit < 0.0 || unit > 1.0)) || std::abs(unit) > MAX_CHANNEL ||
                  (hsv && value < 0.0) || (form == "rgba255" && value != std::round(value))) {
                    return false;
                }
                converted[i] = static_cast<f32>(unit);
            }
            if (form == "hsva") {
                set_hsv(converted, {converted[0], converted[1], converted[2]});
            }
            std::copy_n(converted.begin(), std::min(channels.size(), values.size()), channels.begin());
            return true;
        }

        void paint_band(const painter &paint, const rect &area, usize index, bool hsv, bool disabled) {
            constexpr std::array<colour_token, 4> AXES = {
                colour_token::AXIS_X, colour_token::AXIS_Y, colour_token::AXIS_Z, colour_token::MUTED,
            };
            const f32 radius = paint.tokens().px(metric::RADIUS_FIELD);
            if (disabled || !hsv || index == 3) {
                paint.fill(area, disabled ? colour_token::CONTROL : AXES[index], radius, corner_flags::LEFT);
            } else if (index == 0) {
                constexpr std::array<theme_colour, 7> RAINBOW = {{
                    {255, 0, 0, 255}, {255, 255, 0, 255}, {0, 255, 0, 255}, {0, 255, 255, 255},
                    {0, 0, 255, 255}, {255, 0, 255, 255}, {255, 0, 0, 255},
                }};
                const f32 step = area.height() / 6.0f;
                rect band = area;
                for (usize i = 1; i < RAINBOW.size(); ++i) {
                    band.max.y = area.min.y + step * static_cast<f32>(i);
                    const auto &top = RAINBOW[i - 1];
                    const auto &bottom = RAINBOW[i];
                    paint.fill_gradient(band, top, top, bottom, bottom);
                    band.min.y = band.max.y;
                }
            } else {
                constexpr theme_colour SATURATION = {242, 242, 242, 255};
                constexpr theme_colour DARK = {36, 36, 36, 255};
                constexpr theme_colour GREY = {116, 116, 116, 255};
                const auto &field = paint.tokens().colour(colour_token::SUNKEN);
                const auto value = theme_contrast_ratio(field, DARK) > theme_contrast_ratio(field, GREY) ? DARK : GREY;
                paint.fill_colour(area, index == 1 ? SATURATION : value, radius, corner_flags::LEFT);
            }
        }

        [[nodiscard]] edit_result edit_channels(
          std::string_view key,
          std::span<f32> channels,
          const colour_field_props &props,
          const rect &bounds,
          bool hsv
        ) {
            widget_scope scope(key, bounds, frame_options(widget_kind::VECTOR_FIELD));
            const layout_guard layout;
            const id_scope ids(key);
            const auto &tokens = require_kit().tokens();
            const auto boxes = arrange_vector(channels.size(), bounds, tokens, vector_tags::CHANNELS);
            scope.describe(colour_token::CLEAR, colour_token::CLEAR, colour_token::AXIS_TEXT, type_role::AXIS);
            edit_result result = {};
            hsv_colour colour = {};
            if (hsv) {
                colour = as_hsv(channels);
                // Grey has no hue, and black has no saturation. Keep both controls usable through either colour.
                const f32 hue = stored_f32("hue");
                if (colour.s == 0.0f || (colour.h == 0.0f && hue == 1.0f)) {
                    colour.h = hue;
                }
                if (colour.v == 0.0f) {
                    colour.s = stored_f32("saturation");
                }
            }
            for (usize i = 0; i < channels.size(); ++i) {
                const slot_box band = boxes.box(2 * i);
                const slot_box field = boxes.box(2 * i + 1);
                if (scope.visible()) {
                    const rect line{{band.start, bounds.min.y}, {band.end(), bounds.max.y}};
                    paint_band(scope.paint(), line, i, hsv, scope.disabled());
                }
                const rect area{{field.start, bounds.min.y}, {field.end(), bounds.max.y}};
                number_field_props number = {};
                number.marks = props.marks;
                number.corners = corner_flags::RIGHT;
                const bool extended = props.hdr && (hsv ? i == 2 : i < 3);
                const f64 scale = hsv ? (i == 0 ? 360.0 : 100.0) : 255.0;
                number.minimum = extended && !hsv ? -MAX_CHANNEL * scale : 0.0;
                number.maximum = extended ? MAX_CHANNEL * scale : scale;
                number.speed = hsv && i != 0 ? 0.5 : 1.0;
                number.decimals = hsv ? -1 : 0;
                if (hsv) {
                    number.unit = i == 0 ? ANGLE_UNIT : "%";
                }
                const f32 share = i == 0 ? colour.h : i == 1 ? colour.s : i == 2 ? colour.v : channels[i];
                const f64 before = hsv ? static_cast<f64>(share) * scale : byte_value(channels[i]);
                number.rounded = hsv && before <= MAX_CHANNEL;
                f64 value = before;
                const edit_result step = number_field(KEYS[i], value, number, area);
                join_results(result, step);
                if (!hsv) {
                    value = std::round(value);
                }
                if (before == value || !std::isfinite(value)) {
                    continue;
                }
                const f32 changed = static_cast<f32>(value / scale);
                if (!hsv || i == 3) {
                    channels[i] = changed;
                } else {
                    if (i == 0) {
                        colour.h = changed;
                    } else if (i == 1) {
                        colour.s = changed;
                    } else {
                        colour.v = changed;
                    }
                    set_hsv(channels, colour);
                }
            }
            if (hsv) {
                store_f32("hue", colour.h);
                store_f32("saturation", colour.s);
            }
            return result;
        }

        [[nodiscard]] edit_result edit_packed(
          std::string_view key,
          std::span<f32> channels,
          field_mark_flags marks,
          const rect &bounds,
          bool hex
        ) {
            const bool alpha = channels.size() == 4;
            const theme_colour shown = shown_colour(channels);
            if (hex) {
                // As in the picker, reuse the string between calls. The kit's edit session owns any text in progress.
                static std::string sText = {};
                format_hex(sText, shown, alpha);
                const text_field_props props = {.role = type_role::MONO, .marks = marks};
                edit_result result = text_field(key, sText, props, bounds);
                if (result.committed && !read_hex(sText, channels)) {
                    return {.cancelled = true, .refused = true};
                }
                return result;
            }
            const u64 before = packed_colour(shown, alpha);
            u64 value = before;
            // A value just beyond the range is refused, including input clamped to this sentinel by number_field.
            const f64 limit = alpha ? 4294967296.0 : 16777216.0;
            const number_field_props props = {.speed = 1.0, .minimum = 0.0, .maximum = limit, .marks = marks};
            const edit_result result = number_field(key, value, props, bounds);
            if (value >= static_cast<u64>(limit)) {
                if (result.committed) {
                    return {.cancelled = true, .refused = true};
                }
                value = static_cast<u64>(limit) - 1u;
            }
            if (value != before) {
                unpack_colour(static_cast<u32>(value), channels);
            }
            return result;
        }
    }

    edit_result colour_values(
      std::string_view key,
      std::span<f32> channels,
      const colour_field_props &props,
      const rect &bounds,
      std::string_view form
    ) {
        const id_scope mode(form);
        std::array<f32, 4> before = {};
        std::copy(channels.begin(), channels.end(), before.begin());
        edit_result result = form == "hex" || form == "integer" ?
          edit_packed(key, channels, props.marks, bounds, form == "hex") :
          edit_channels(key, channels, props, bounds, form == "hsva");
        // A displayed byte or HSV triple can lose precision. Restore the exact original floats on cancellation.
        const id_scope ids(key);
        if (result.started) {
            store_bool("dragging", drag_of_frame() != 0 && !result.committed);
            for (usize i = 0; i < channels.size(); ++i) {
                store_f32(ORIGINAL[i], before[i]);
            }
        }
        if (result.cancelled && stored_bool("dragging")) {
            for (usize i = 0; i < channels.size(); ++i) {
                channels[i] = stored_f32(ORIGINAL[i], channels[i]);
            }
        }
        if (result.committed || result.cancelled) {
            store_bool("dragging", false);
        }
        result.changed = !std::equal(channels.begin(), channels.end(), before.begin());
        return result;
    }

    std::string colour_text(std::span<const f32> channels, bool hdr, std::string_view form) {
        const bool alpha = channels.size() == 4;
        if (form == "hex" || form == "integer") {
            const theme_colour shown = hdr ? shown_hdr_colour(channels) : shown_colour(channels);
            if (form == "integer") {
                return std::to_string(packed_colour(shown, alpha));
            }
            std::string hex = {};
            format_hex(hex, shown, alpha);
            return hex;
        }
        std::string result(form);
        result += '(';
        const auto hsv = as_hsv(channels);
        for (usize i = 0; i < channels.size(); ++i) {
            if (i != 0) {
                result += ", ";
            }
            if (form == "hsva") {
                const f32 share = i == 0 ? hsv.h : i == 1 ? hsv.s : i == 2 ? hsv.v : channels[i];
                const f64 scaled = static_cast<f64>(share) * (i == 0 ? 360.0 : 100.0);
                result += scaled > MAX_CHANNEL ?
                  std::format("{}", scaled) : std::format("{}", static_cast<f32>(scaled));
            } else if (form == "rgba255") {
                result += std::format("{:.0f}", byte_value(channels[i]));
            } else {
                result += std::format("{}", channels[i]);
            }
        }
        result += ')';
        return result;
    }

    bool read_colour(std::string_view text, std::span<f32> channels, bool hdr) {
        text = core::str::trim(text);
        if (text.empty() || text.size() > 4096 || (channels.size() != 3 && channels.size() != 4)) {
            return false;
        }
        if (text.front() == '#') {
            return read_hex(text, channels);
        }
        if (text.front() == '[' || text.find('(') != std::string_view::npos) {
            return read_tuple(text, channels, hdr);
        }
        u32 packed = 0;
        const auto end = text.data() + text.size();
        const auto parsed = std::from_chars(text.data(), end, packed);
        if (parsed.ec != std::errc() || parsed.ptr != end || (channels.size() == 3 && packed > 0xffffffu)) {
            return false;
        }
        unpack_colour(packed, channels);
        return true;
    }
}
