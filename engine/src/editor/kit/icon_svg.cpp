#include "conjure/editor/kit/icons.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <format>
#include <limits>
#include <numbers>
#include <optional>
#include <system_error>
#include <utility>

// The strict SVG subset of the kit's icons (docs/design/04b_editor_widget_kit.md 3.16.6): a small XML scanner, the
// presentation attributes with SVG's inheritance, the basic shapes and the path grammar of SVG 1.1 (section 8.3), arcs
// converted to cubics through the endpoint-to-centre conversion of its implementation notes (F.6.5). Pure: no ImGui.

namespace conjure::editor::kit {

    namespace {

        /*-------------------------------------------------------------------*/
        // Constants

        // The cubic that approximates a quarter circle of radius 1 puts its control points this far along the tangents.
        constexpr f32 QUARTER_ARC_KAPPA = 0.5522847498f;

        // An arc is split into pieces of at most a quarter turn, so each cubic stays close to the circle.
        constexpr f32 MAX_ARC_PIECE = std::numbers::pi_v<f32> * 0.5f;

        constexpr std::array<std::string_view, 10> PRESENTATION_ATTRIBUTES = {
            "fill", "fill-rule", "stroke", "stroke-width", "stroke-linecap", "stroke-linejoin", "stroke-dasharray",
            "opacity", "fill-opacity", "stroke-opacity",
        };

        /*-------------------------------------------------------------------*/
        // Small helpers

        [[nodiscard]] bool is_space(char character) noexcept {
            return character == ' ' || character == '\t' || character == '\n' || character == '\r';
        }

        [[nodiscard]] bool is_name_character(char character) noexcept {
            return (character >= 'a' && character <= 'z') || (character >= 'A' && character <= 'Z') ||
              (character >= '0' && character <= '9') || character == '-' || character == '_' || character == ':' ||
              character == '.';
        }

        [[nodiscard]] bool contains_name(std::span<const std::string_view> names, std::string_view name) noexcept {
            return std::find(names.begin(), names.end(), name) != names.end();
        }

        [[nodiscard]] std::string child_path(std::string_view parent, std::string_view child) {
            return std::format("{}.{}", parent, child);
        }

        /// <summary>
        /// A number of SVG's grammar at the start of 'text' (sign, digits, fraction, exponent); its length, or 0.
        /// </summary>
        [[nodiscard]] usize scan_number(std::string_view text) noexcept {
            usize cursor = 0;
            if (cursor < text.size() && (text[cursor] == '+' || text[cursor] == '-')) {
                ++cursor;
            }
            usize digits = 0;
            while (cursor < text.size() && text[cursor] >= '0' && text[cursor] <= '9') {
                ++cursor;
                ++digits;
            }
            if (cursor < text.size() && text[cursor] == '.') {
                ++cursor;
                while (cursor < text.size() && text[cursor] >= '0' && text[cursor] <= '9') {
                    ++cursor;
                    ++digits;
                }
            }
            if (digits == 0) {
                return 0;
            }
            if (cursor < text.size() && (text[cursor] == 'e' || text[cursor] == 'E')) {
                usize exponent = cursor + 1;
                if (exponent < text.size() && (text[exponent] == '+' || text[exponent] == '-')) {
                    ++exponent;
                }
                usize exponentDigits = 0;
                while (exponent < text.size() && text[exponent] >= '0' && text[exponent] <= '9') {
                    ++exponent;
                    ++exponentDigits;
                }
                if (exponentDigits > 0) {
                    cursor = exponent;
                }
            }
            return cursor;
        }

        [[nodiscard]] std::optional<f32> to_number(std::string_view text) noexcept {
            // from_chars refuses a leading '+', which SVG allows.
            if (!text.empty() && text.front() == '+') {
                text.remove_prefix(1);
            }
            f32 value = 0.0f;
            const std::from_chars_result read = std::from_chars(text.data(), text.data() + text.size(), value);
            if (read.ec != std::errc() || read.ptr != text.data() + text.size() || !std::isfinite(value)) {
                return std::nullopt;
            }
            return value;
        }

        /// <summary>
        /// The whole attribute value as one number; nullopt when it is anything else.
        /// </summary>
        [[nodiscard]] std::optional<f32> parse_single_number(std::string_view text) noexcept {
            while (!text.empty() && is_space(text.front())) {
                text.remove_prefix(1);
            }
            while (!text.empty() && is_space(text.back())) {
                text.remove_suffix(1);
            }
            const usize length = scan_number(text);
            if (length == 0 || length != text.size()) {
                return std::nullopt;
            }
            return to_number(text);
        }

        /// <summary>
        /// A list of numbers separated by spaces and commas; false on anything else.
        /// </summary>
        [[nodiscard]] bool parse_number_list(std::string_view text, std::vector<f32> &values) {
            values.clear();
            usize cursor = 0;
            while (cursor < text.size()) {
                if (is_space(text[cursor]) || text[cursor] == ',') {
                    ++cursor;
                    continue;
                }
                const usize length = scan_number(text.substr(cursor));
                if (length == 0) {
                    return false;
                }
                const std::optional<f32> value = to_number(text.substr(cursor, length));
                if (!value.has_value()) {
                    return false;
                }
                values.push_back(*value);
                cursor += length;
            }
            return true;
        }

        /*-------------------------------------------------------------------*/
        // Transforms and style

        /// <summary>
        /// The only transforms of the subset: a scale about the origin followed by a translation.
        /// </summary>
        struct affine {
            math::vec2 scale = math::vec2(1.0f, 1.0f);
            math::vec2 offset = math::vec2(0.0f, 0.0f);

            [[nodiscard]] math::vec2 apply(const math::vec2 &point) const noexcept {
                return math::vec2(point.x * scale.x + offset.x, point.y * scale.y + offset.y);
            }

            /// <summary>
            /// This transform applied after 'inner' (the inner one acts on the point first).
            /// </summary>
            [[nodiscard]] affine after(const affine &inner) const noexcept {
                affine combined = {};
                combined.scale = math::vec2(scale.x * inner.scale.x, scale.y * inner.scale.y);
                combined.offset = apply(inner.offset);
                return combined;
            }

            [[nodiscard]] f32 width_scale() const noexcept {
                return (std::abs(scale.x) + std::abs(scale.y)) * 0.5f;
            }
        };

        /// <summary>
        /// The inherited presentation of an element; the root starts with SVG's initial values.
        /// </summary>
        struct style_state {
            icon_paint fill = icon_paint{icon_paint_kind::LITERAL, colour_token::CLEAR, theme_colour{0, 0, 0, 255}};
            icon_fill_rule fillRule = icon_fill_rule::NONZERO;
            icon_paint stroke = {};
            f32 strokeWidth = 1.0f;
            icon_line_cap cap = icon_line_cap::BUTT;
            icon_line_join join = icon_line_join::MITER;
            std::vector<f32> dashes = {};
            f32 opacity = 1.0f;
            f32 fillOpacity = 1.0f;
            f32 strokeOpacity = 1.0f;
        };

        struct attribute {
            std::string_view name = {};
            std::string_view value = {};
        };

        /*-------------------------------------------------------------------*/
        // Path data (SVG 1.1, 8.3)

        /// <summary>
        /// Why a path builder stopped taking commands.
        /// </summary>
        enum class build_failure : u8 {
            NONE = 0,
            OUT_OF_RANGE,               // a point far outside the viewBox, or not a finite number
            TOO_MANY_COMMANDS,          // the icon's ICON_MAX_COMMANDS are used up
            UNCOMPUTABLE_ARC            // radii so far from the end point's distance that the arc overflows
        };

        [[nodiscard]] std::string describe(build_failure failure) {
            switch (failure) {
                case build_failure::OUT_OF_RANGE:
                    return "a point lies further outside the viewBox than the viewBox's longer side";
                case build_failure::TOO_MANY_COMMANDS:
                    return std::format("the icon is too complex: more than {} path commands", ICON_MAX_COMMANDS);
                case build_failure::UNCOMPUTABLE_ARC:
                    return "the arc's radii are out of range";
                case build_failure::NONE:
                    break;
            }
            return {};
        }

        /// <summary>
        /// What every shape of an icon shares: where its points may lie and how many commands are left.
        /// </summary>
        struct path_limits {
            rect allowed = {};              // the viewBox grown by its longer side on every side
            bool bounded = false;           // false while the viewBox is unusable (a problem already)
            usize commandsLeft = ICON_MAX_COMMANDS;
        };

        /// <summary>
        /// Converts one path's data into absolute commands under a transform. It stops taking commands at the first
        /// one that breaks the limits (failure() says why); what came before stays.
        /// </summary>
        class path_builder {
            private:
                std::vector<icon_command> &mCommands;
                const affine &mTransform;
                path_limits &mLimits;
                math::vec2 mCurrent = math::vec2(0.0f, 0.0f);
                math::vec2 mSubpathStart = math::vec2(0.0f, 0.0f);
                math::vec2 mLastControl = math::vec2(0.0f, 0.0f);
                char mLastCommand = 0;
                bool mOpen = false;                 // a subpath was started and not closed
                build_failure mFailure = build_failure::NONE;

            public:
                path_builder(std::vector<icon_command> &commands, const affine &transform, path_limits &limits) :
                    mCommands(commands),
                    mTransform(transform),
                    mLimits(limits) {}

            public:
                [[nodiscard]] build_failure failure() const noexcept {
                    return mFailure;
                }

                void move_to(const math::vec2 &point) {
                    mCurrent = point;
                    mSubpathStart = point;
                    mOpen = true;
                    emit(icon_command_kind::MOVE, point, point, point);
                }

                void line_to(const math::vec2 &point) {
                    ensure_open();
                    mCurrent = point;
                    emit(icon_command_kind::LINE, point, point, point);
                }

                void cubic_to(const math::vec2 &first, const math::vec2 &second, const math::vec2 &end) {
                    ensure_open();
                    mCurrent = end;
                    emit(icon_command_kind::CUBIC, first, second, end);
                }

                void quadratic_to(const math::vec2 &control, const math::vec2 &end) {
                    const math::vec2 first = mCurrent + (control - mCurrent) * (2.0f / 3.0f);
                    const math::vec2 second = end + (control - end) * (2.0f / 3.0f);
                    cubic_to(first, second, end);
                }

                /// <summary>
                /// Closes the subpath. A drawing command after it starts the next subpath at the same start point
                /// (SVG 1.1, 8.3.3), so the next command emits a MOVE there first.
                /// </summary>
                void close() {
                    if (!mOpen) {
                        return;
                    }
                    icon_command command = {};
                    command.kind = icon_command_kind::CLOSE;
                    push(command);
                    mCurrent = mSubpathStart;
                    mOpen = false;
                }

                /// <summary>
                /// An elliptical arc from the current point (SVG 1.1 F.6.5), as cubics of at most a quarter turn.
                /// </summary>
                void arc_to(math::vec2 radii, f32 rotationDegrees, bool largeArc, bool sweep, const math::vec2 &end) {
                    const math::vec2 start = mCurrent;
                    radii = math::vec2(std::abs(radii.x), std::abs(radii.y));
                    if (start == end) {
                        return;
                    }
                    if (radii.x == 0.0f || radii.y == 0.0f) {
                        line_to(end);
                        return;
                    }
                    const f32 rotation = rotationDegrees * std::numbers::pi_v<f32> / 180.0f;
                    const f32 cosine = std::cos(rotation);
                    const f32 sine = std::sin(rotation);
                    const math::vec2 half = (start - end) * 0.5f;
                    const math::vec2 prime(cosine * half.x + sine * half.y, -sine * half.x + cosine * half.y);

                    // Radii too small to reach the end are scaled up just enough (F.6.6).
                    const f32 lambda = (prime.x * prime.x) / (radii.x * radii.x) +
                      (prime.y * prime.y) / (radii.y * radii.y);
                    if (lambda > 1.0f) {
                        radii *= std::sqrt(lambda);
                    }
                    const f32 rx2 = radii.x * radii.x;
                    const f32 ry2 = radii.y * radii.y;
                    const f32 numerator = rx2 * ry2 - rx2 * prime.y * prime.y - ry2 * prime.x * prime.x;
                    const f32 denominator = rx2 * prime.y * prime.y + ry2 * prime.x * prime.x;
                    f32 factor = denominator > 0.0f ? std::sqrt(std::max(0.0f, numerator / denominator)) : 0.0f;
                    if (largeArc == sweep) {
                        factor = -factor;
                    }
                    const math::vec2 centrePrime(
                      factor * radii.x * prime.y / radii.y,
                      -factor * radii.y * prime.x / radii.x
                    );
                    const math::vec2 middle = (start + end) * 0.5f;
                    const math::vec2 centre(
                      cosine * centrePrime.x - sine * centrePrime.y + middle.x,
                      sine * centrePrime.x + cosine * centrePrime.y + middle.y
                    );
                    const auto angle_of = [](const math::vec2 &from, const math::vec2 &to) noexcept {
                        const f32 dot = from.x * to.x + from.y * to.y;
                        const f32 cross = from.x * to.y - from.y * to.x;
                        return std::atan2(cross, dot);
                    };
                    const math::vec2 startVector(
                      (prime.x - centrePrime.x) / radii.x,
                      (prime.y - centrePrime.y) / radii.y
                    );
                    const math::vec2 endVector(
                      (-prime.x - centrePrime.x) / radii.x,
                      (-prime.y - centrePrime.y) / radii.y
                    );
                    const f32 startAngle = angle_of(math::vec2(1.0f, 0.0f), startVector);
                    f32 sweepAngle = angle_of(startVector, endVector);
                    const f32 fullTurn = 2.0f * std::numbers::pi_v<f32>;
                    if (!sweep && sweepAngle > 0.0f) {
                        sweepAngle -= fullTurn;
                    } else if (sweep && sweepAngle < 0.0f) {
                        sweepAngle += fullTurn;
                    }
                    // Radii that underflow or overflow when squared leave infinities and NaNs behind; such an arc is
                    // refused rather than drawn from them.
                    const bool finite = std::isfinite(radii.x) && std::isfinite(radii.y) && std::isfinite(centre.x) &&
                      std::isfinite(centre.y) && std::isfinite(startAngle) && std::isfinite(sweepAngle);
                    if (!finite) {
                        fail(build_failure::UNCOMPUTABLE_ARC);
                        return;
                    }

                    // The sweep is finite and at most a full turn, so the count is a small whole number.
                    const f32 quarterTurns = std::ceil(std::abs(sweepAngle) / MAX_ARC_PIECE);
                    const i32 pieces = static_cast<i32>(std::clamp(quarterTurns, 1.0f, 4.0f));
                    const f32 step = sweepAngle / static_cast<f32>(pieces);
                    const f32 handle = 4.0f / 3.0f * std::tan(step / 4.0f);
                    const auto point_at = [&](f32 angle, f32 radiusScale) noexcept {
                        const f32 x = radii.x * std::cos(angle) * radiusScale;
                        const f32 y = radii.y * std::sin(angle) * radiusScale;
                        return math::vec2(cosine * x - sine * y + centre.x, sine * x + cosine * y + centre.y);
                    };
                    const auto derivative_at = [&](f32 angle) noexcept {
                        const f32 x = -radii.x * std::sin(angle);
                        const f32 y = radii.y * std::cos(angle);
                        return math::vec2(cosine * x - sine * y, sine * x + cosine * y);
                    };
                    f32 angle = startAngle;
                    for (i32 piece = 0; piece < pieces; ++piece) {
                        const f32 next = angle + step;
                        const math::vec2 from = point_at(angle, 1.0f);
                        const math::vec2 to = piece + 1 == pieces ? end : point_at(next, 1.0f);
                        cubic_to(from + derivative_at(angle) * handle, to - derivative_at(next) * handle, to);
                        angle = next;
                    }
                }

                /// <summary>
                /// Parses the path data; "" on success, otherwise the reason it stopped. Commands read before the
                /// error stay (SVG renders a path up to its first error).
                /// </summary>
                [[nodiscard]] std::string parse(std::string_view data) {
                    usize cursor = 0;
                    char command = 0;
                    const auto skip_separators = [&]() noexcept {
                        while (cursor < data.size() && (is_space(data[cursor]) || data[cursor] == ',')) {
                            ++cursor;
                        }
                    };
                    const auto number = [&](f32 &value) noexcept {
                        skip_separators();
                        const usize length = scan_number(data.substr(cursor));
                        if (length == 0) {
                            return false;
                        }
                        const std::optional<f32> read = to_number(data.substr(cursor, length));
                        if (!read.has_value()) {
                            return false;
                        }
                        value = *read;
                        cursor += length;
                        return true;
                    };
                    const auto flag = [&](bool &value) noexcept {
                        skip_separators();
                        if (cursor >= data.size() || (data[cursor] != '0' && data[cursor] != '1')) {
                            return false;
                        }
                        value = data[cursor] == '1';
                        ++cursor;
                        return true;
                    };
                    const auto point = [&](math::vec2 &value) noexcept {
                        return number(value.x) && number(value.y);
                    };

                    skip_separators();
                    if (cursor < data.size() && data[cursor] != 'M' && data[cursor] != 'm') {
                        return "path data must start with a moveto (M or m)";
                    }
                    while (true) {
                        skip_separators();
                        if (cursor >= data.size()) {
                            return {};
                        }
                        const char character = data[cursor];
                        if (std::string_view("MmLlHhVvCcSsQqTtAaZz").find(character) != std::string_view::npos) {
                            command = character;
                            ++cursor;
                            if (command == 'Z' || command == 'z') {
                                close();
                                if (mFailure != build_failure::NONE) {
                                    return std::format("{} at offset {}", describe(mFailure), cursor - 1);
                                }
                                mLastCommand = command;
                                continue;
                            }
                        } else if (command == 0 || command == 'Z' || command == 'z') {
                            return std::format("unexpected '{}' at offset {}", character, cursor);
                        }
                        // Implicit repetition: after a moveto, further pairs are linetos of the same case.
                        const usize before = cursor;
                        const std::string failure = parse_one(command, number, flag, point);
                        if (!failure.empty()) {
                            return std::format("{} at offset {}", failure, before);
                        }
                        if (mFailure != build_failure::NONE) {
                            return std::format("{} at offset {}", describe(mFailure), before);
                        }
                        if (command == 'M') {
                            command = 'L';
                        } else if (command == 'm') {
                            command = 'l';
                        }
                    }
                }

            private:
                void ensure_open() {
                    if (!mOpen) {
                        move_to(mCurrent);
                    }
                }

                void fail(build_failure failure) noexcept {
                    if (mFailure == build_failure::NONE) {
                        mFailure = failure;
                    }
                }

                /// <summary>
                /// True when a transformed point is finite and inside the allowed area (any finite point while the
                /// viewBox is unusable). A NaN fails every comparison, so it is refused too.
                /// </summary>
                [[nodiscard]] bool usable(const math::vec2 &point) const noexcept {
                    if (!std::isfinite(point.x) || !std::isfinite(point.y)) {
                        return false;
                    }
                    if (!mLimits.bounded) {
                        return true;
                    }
                    const rect &allowed = mLimits.allowed;
                    return point.x >= allowed.min.x && point.x <= allowed.max.x && point.y >= allowed.min.y &&
                      point.y <= allowed.max.y;
                }

                void push(const icon_command &command) {
                    if (mFailure != build_failure::NONE) {
                        return;
                    }
                    if (mLimits.commandsLeft == 0) {
                        fail(build_failure::TOO_MANY_COMMANDS);
                        return;
                    }
                    --mLimits.commandsLeft;
                    mCommands.push_back(command);
                }

                void emit(
                  icon_command_kind kind,
                  const math::vec2 &first,
                  const math::vec2 &second,
                  const math::vec2 &end
                ) {
                    icon_command command = {};
                    command.kind = kind;
                    if (kind == icon_command_kind::CUBIC) {
                        command.points = {mTransform.apply(first), mTransform.apply(second), mTransform.apply(end)};
                    } else {
                        command.points = {mTransform.apply(end), math::vec2(0.0f, 0.0f), math::vec2(0.0f, 0.0f)};
                    }
                    const usize used = kind == icon_command_kind::CUBIC ? 3 : 1;
                    for (usize index = 0; index < used; ++index) {
                        if (!usable(command.points[index])) {
                            fail(build_failure::OUT_OF_RANGE);
                            return;
                        }
                    }
                    push(command);
                }

                template <typename NumberFunction, typename FlagFunction, typename PointFunction>
                [[nodiscard]] std::string parse_one(
                  char command,
                  const NumberFunction &number,
                  const FlagFunction &flag,
                  const PointFunction &point
                ) {
                    const bool relative = command >= 'a' && command <= 'z';
                    const math::vec2 origin = relative ? mCurrent : math::vec2(0.0f, 0.0f);
                    const char upper = relative ? static_cast<char>(command - 'a' + 'A') : command;
                    math::vec2 first(0.0f, 0.0f);
                    math::vec2 second(0.0f, 0.0f);
                    math::vec2 end(0.0f, 0.0f);
                    f32 value = 0.0f;
                    switch (upper) {
                        case 'M':
                            if (!point(end)) {
                                return "expected a coordinate pair";
                            }
                            move_to(origin + end);
                            mLastControl = mCurrent;
                            break;
                        case 'L':
                            if (!point(end)) {
                                return "expected a coordinate pair";
                            }
                            line_to(origin + end);
                            mLastControl = mCurrent;
                            break;
                        case 'H':
                            if (!number(value)) {
                                return "expected a number";
                            }
                            line_to(math::vec2(relative ? mCurrent.x + value : value, mCurrent.y));
                            mLastControl = mCurrent;
                            break;
                        case 'V':
                            if (!number(value)) {
                                return "expected a number";
                            }
                            line_to(math::vec2(mCurrent.x, relative ? mCurrent.y + value : value));
                            mLastControl = mCurrent;
                            break;
                        case 'C':
                            if (!point(first) || !point(second) || !point(end)) {
                                return "expected three coordinate pairs";
                            }
                            cubic_to(origin + first, origin + second, origin + end);
                            mLastControl = origin + second;
                            break;
                        case 'S': {
                            if (!point(second) || !point(end)) {
                                return "expected two coordinate pairs";
                            }
                            const bool smooth = mLastCommand == 'C' || mLastCommand == 'c' || mLastCommand == 'S' ||
                              mLastCommand == 's';
                            const math::vec2 reflected = smooth ? mCurrent * 2.0f - mLastControl : mCurrent;
                            cubic_to(reflected, origin + second, origin + end);
                            mLastControl = origin + second;
                            break;
                        }
                        case 'Q':
                            if (!point(first) || !point(end)) {
                                return "expected two coordinate pairs";
                            }
                            quadratic_to(origin + first, origin + end);
                            mLastControl = origin + first;
                            break;
                        case 'T': {
                            if (!point(end)) {
                                return "expected a coordinate pair";
                            }
                            const bool smooth = mLastCommand == 'Q' || mLastCommand == 'q' || mLastCommand == 'T' ||
                              mLastCommand == 't';
                            const math::vec2 control = smooth ? mCurrent * 2.0f - mLastControl : mCurrent;
                            quadratic_to(control, origin + end);
                            mLastControl = control;
                            break;
                        }
                        case 'A': {
                            math::vec2 radii(0.0f, 0.0f);
                            f32 rotation = 0.0f;
                            bool largeArc = false;
                            bool sweep = false;
                            if (!point(radii) || !number(rotation) || !flag(largeArc) || !flag(sweep) || !point(end)) {
                                return "expected rx ry rotation large-arc-flag sweep-flag x y";
                            }
                            arc_to(radii, rotation, largeArc, sweep, origin + end);
                            mLastControl = mCurrent;
                            break;
                        }
                        default:
                            return "unknown command";
                    }
                    mLastCommand = command;
                    return {};
                }
        };

        /*-------------------------------------------------------------------*/
        // The document

        class svg_reader {
            private:
                std::string_view mText = {};
                usize mCursor = 0;
                icon_parse_result &mResult;
                path_limits mLimits = {};
                usize mElements = 0;
                bool mStopped = false;          // a malformed tag or a limit: nothing after it is read

            public:
                svg_reader(std::string_view text, icon_parse_result &result) :
                    mText(text),
                    mResult(result) {}

            public:
                void read() {
                    constexpr std::string_view UTF8_BOM = "\xEF\xBB\xBF";
                    if (mText.starts_with(UTF8_BOM)) {
                        mCursor = UTF8_BOM.size();
                    }
                    skip_misc();
                    if (rest().starts_with("<?xml")) {
                        const usize end = mText.find("?>", mCursor);
                        if (end == std::string_view::npos) {
                            stop("", "the XML declaration is not closed");
                            return;
                        }
                        mCursor = end + 2;
                    }
                    skip_misc();
                    if (mStopped) {
                        return;
                    }
                    const bool longerName = mCursor + 4 < mText.size() && is_name_character(mText[mCursor + 4]);
                    if (!rest().starts_with("<svg") || longerName) {
                        stop("", "the document's root element must be <svg>");
                        return;
                    }
                    ++mCursor;
                    (void) read_name();
                    std::vector<attribute> attributes = {};
                    bool selfClosing = false;
                    if (!read_attributes("svg", attributes, selfClosing)) {
                        return;
                    }
                    style_state style = {};
                    const affine identity = {};
                    bool hasViewBox = false;
                    for (const attribute &entry : attributes) {
                        if (entry.name == "viewBox") {
                            hasViewBox = read_view_box(entry.value);
                        } else if (entry.name == "xmlns" || entry.name == "width" || entry.name == "height") {
                            continue;
                        } else if (!apply_presentation("svg", entry, style)) {
                            problem(child_path("svg", entry.name), "unsupported attribute");
                        }
                    }
                    if (!hasViewBox && !has_problem_at("svg.viewBox")) {
                        problem("svg.viewBox", "missing: the root needs viewBox=\"x y width height\"");
                    }
                    if (!selfClosing) {
                        read_children("svg", "svg", style, identity, 0);
                    }
                    if (mStopped) {
                        return;
                    }
                    skip_misc();
                    if (mCursor < mText.size() && !mStopped) {
                        problem("", "content after the root element");
                    }
                }

            private:
                [[nodiscard]] std::string_view rest() const noexcept {
                    return mText.substr(std::min(mCursor, mText.size()));
                }

                void problem(std::string path, std::string message) {
                    mResult.problems.push_back({std::move(path), std::move(message)});
                }

                void stop(std::string path, std::string message) {
                    problem(std::move(path), std::move(message));
                    mStopped = true;
                }

                [[nodiscard]] bool has_problem_at(std::string_view path) const noexcept {
                    for (const icon_problem &existing : mResult.problems) {
                        if (existing.path == path) {
                            return true;
                        }
                    }
                    return false;
                }

                /// <summary>
                /// Skips white space and comments.
                /// </summary>
                void skip_misc() {
                    while (mCursor < mText.size()) {
                        if (is_space(mText[mCursor])) {
                            ++mCursor;
                            continue;
                        }
                        if (rest().starts_with("<!--")) {
                            const usize end = mText.find("-->", mCursor + 4);
                            if (end == std::string_view::npos) {
                                stop("", "a comment is not closed");
                                return;
                            }
                            mCursor = end + 3;
                            continue;
                        }
                        return;
                    }
                }

                [[nodiscard]] std::string_view read_name() {
                    const usize start = mCursor;
                    while (mCursor < mText.size() && is_name_character(mText[mCursor])) {
                        ++mCursor;
                    }
                    return mText.substr(start, mCursor - start);
                }

                void skip_spaces() noexcept {
                    while (mCursor < mText.size() && is_space(mText[mCursor])) {
                        ++mCursor;
                    }
                }

                /// <summary>
                /// Reads a start tag's attributes up to '>' or '/>'; false (and the scan stops) when it is malformed.
                /// </summary>
                bool read_attributes(std::string_view path, std::vector<attribute> &attributes, bool &selfClosing) {
                    usize count = 0;
                    while (true) {
                        skip_spaces();
                        if (mCursor >= mText.size()) {
                            stop(std::string(path), "the tag is not closed");
                            return false;
                        }
                        if (mText[mCursor] == '>') {
                            ++mCursor;
                            selfClosing = false;
                            return true;
                        }
                        if (rest().starts_with("/>")) {
                            mCursor += 2;
                            selfClosing = true;
                            return true;
                        }
                        const std::string_view name = read_name();
                        if (name.empty()) {
                            stop(std::string(path), std::format("unexpected '{}' in the tag", mText[mCursor]));
                            return false;
                        }
                        // The duplicate check below compares with every earlier attribute, so the count is bounded.
                        ++count;
                        if (count > ICON_MAX_ATTRIBUTES) {
                            stop(std::string(path), std::format("more than {} attributes", ICON_MAX_ATTRIBUTES));
                            return false;
                        }
                        skip_spaces();
                        if (mCursor >= mText.size() || mText[mCursor] != '=') {
                            stop(child_path(path, name), "expected '=' and a quoted value");
                            return false;
                        }
                        ++mCursor;
                        skip_spaces();
                        if (mCursor >= mText.size() || (mText[mCursor] != '"' && mText[mCursor] != '\'')) {
                            stop(child_path(path, name), "expected a quoted value");
                            return false;
                        }
                        const char quote = mText[mCursor];
                        const usize end = mText.find(quote, mCursor + 1);
                        if (end == std::string_view::npos) {
                            stop(child_path(path, name), "the value is not closed");
                            return false;
                        }
                        const std::string_view value = mText.substr(mCursor + 1, end - mCursor - 1);
                        mCursor = end + 1;
                        bool duplicate = false;
                        for (const attribute &existing : attributes) {
                            duplicate = duplicate || existing.name == name;
                        }
                        if (duplicate) {
                            problem(child_path(path, name), "the attribute is given twice");
                            continue;
                        }
                        if (value.find('&') != std::string_view::npos || value.find('<') != std::string_view::npos) {
                            problem(child_path(path, name), "entities and '<' are not supported in values");
                            continue;
                        }
                        attributes.push_back({name, value});
                    }
                }

                bool read_view_box(std::string_view value) {
                    std::vector<f32> numbers = {};
                    if (!parse_number_list(value, numbers) || numbers.size() != 4) {
                        problem("svg.viewBox", "expected four numbers \"x y width height\"");
                        return false;
                    }
                    const auto size_in_range = [](f32 size) noexcept {
                        return size >= ICON_VIEW_BOX_MIN_SIZE && size <= ICON_VIEW_BOX_MAX_EXTENT;
                    };
                    const bool placed = std::abs(numbers[0]) <= ICON_VIEW_BOX_MAX_EXTENT &&
                      std::abs(numbers[1]) <= ICON_VIEW_BOX_MAX_EXTENT;
                    const rect viewBox{
                      math::vec2(numbers[0], numbers[1]),
                      math::vec2(numbers[0] + numbers[2], numbers[1] + numbers[3])
                    };
                    // A size lost to rounding next to a far corner leaves an empty box, which nothing can be scaled to.
                    const bool usable = size_in_range(numbers[2]) && size_in_range(numbers[3]) && placed &&
                      viewBox.width() > 0.0f && viewBox.height() > 0.0f;
                    if (!usable) {
                        problem(
                          "svg.viewBox",
                          std::format(
                            "expected a positive size from {} to {:.0f} with x and y within {:.0f} of the origin",
                            ICON_VIEW_BOX_MIN_SIZE,
                            ICON_VIEW_BOX_MAX_EXTENT,
                            ICON_VIEW_BOX_MAX_EXTENT
                          )
                        );
                        return false;
                    }
                    mResult.value.viewBox = viewBox;
                    const f32 longer = std::max(viewBox.width(), viewBox.height());
                    mLimits.allowed = rect{
                      viewBox.min - math::vec2(longer, longer),
                      viewBox.max + math::vec2(longer, longer)
                    };
                    mLimits.bounded = true;
                    return true;
                }

                /// <summary>
                /// Applies one presentation attribute to 'style'; false when the attribute is not one. A presentation
                /// attribute with a bad value is reported here and still counts as handled.
                /// </summary>
                bool apply_presentation(std::string_view path, const attribute &entry, style_state &style) {
                    if (!contains_name(PRESENTATION_ATTRIBUTES, entry.name)) {
                        return false;
                    }
                    const std::string attributePath = child_path(path, entry.name);
                    if (entry.name == "fill" || entry.name == "stroke") {
                        const std::optional<icon_paint> paint = parse_paint(entry.value);
                        if (!paint.has_value()) {
                            problem(
                              attributePath,
                              std::format(
                                "'{}' is not a paint: expected none, currentColor, var(--<token>) or #rrggbb",
                                entry.value
                              )
                            );
                            return true;
                        }
                        (entry.name == "fill" ? style.fill : style.stroke) = *paint;
                        return true;
                    }
                    if (entry.name == "fill-rule") {
                        if (entry.value == "nonzero") {
                            style.fillRule = icon_fill_rule::NONZERO;
                        } else if (entry.value == "evenodd") {
                            style.fillRule = icon_fill_rule::EVENODD;
                        } else {
                            problem(attributePath, "expected nonzero or evenodd");
                        }
                        return true;
                    }
                    if (entry.name == "stroke-linecap") {
                        if (entry.value == "butt") {
                            style.cap = icon_line_cap::BUTT;
                        } else if (entry.value == "round") {
                            style.cap = icon_line_cap::ROUND;
                        } else if (entry.value == "square") {
                            style.cap = icon_line_cap::SQUARE;
                        } else {
                            problem(attributePath, "expected butt, round or square");
                        }
                        return true;
                    }
                    if (entry.name == "stroke-linejoin") {
                        if (entry.value == "miter") {
                            style.join = icon_line_join::MITER;
                        } else if (entry.value == "round") {
                            style.join = icon_line_join::ROUND;
                        } else if (entry.value == "bevel") {
                            style.join = icon_line_join::BEVEL;
                        } else {
                            problem(attributePath, "expected miter, round or bevel");
                        }
                        return true;
                    }
                    if (entry.name == "stroke-dasharray") {
                        if (entry.value == "none") {
                            style.dashes.clear();
                            return true;
                        }
                        std::vector<f32> dashes = {};
                        bool usable = parse_number_list(entry.value, dashes) && !dashes.empty();
                        f32 total = 0.0f;
                        for (const f32 dash : dashes) {
                            usable = usable && dash >= 0.0f;
                            total += dash;
                        }
                        if (!usable || !(total > 0.0f)) {
                            problem(
                              attributePath,
                              "expected none or a list of non-negative lengths with a positive sum"
                            );
                            return true;
                        }
                        if (dashes.size() % 2 == 1) {
                            const usize count = dashes.size();
                            for (usize index = 0; index < count; ++index) {
                                dashes.push_back(dashes[index]);
                            }
                        }
                        style.dashes = std::move(dashes);
                        return true;
                    }
                    const std::optional<f32> number = parse_single_number(entry.value);
                    if (entry.name == "stroke-width") {
                        if (!number.has_value() || *number < 0.0f) {
                            problem(attributePath, "expected a non-negative number");
                            return true;
                        }
                        style.strokeWidth = *number;
                        return true;
                    }
                    if (!number.has_value() || *number < 0.0f || *number > 1.0f) {
                        problem(attributePath, "expected a number from 0 to 1");
                        return true;
                    }
                    if (entry.name == "opacity") {
                        style.opacity *= *number;
                    } else if (entry.name == "fill-opacity") {
                        style.fillOpacity = *number;
                    } else {
                        style.strokeOpacity = *number;
                    }
                    return true;
                }

                [[nodiscard]] static std::optional<icon_paint> parse_paint(std::string_view value) {
                    icon_paint paint = {};
                    if (value == "none") {
                        return paint;
                    }
                    if (value == "currentColor") {
                        paint.kind = icon_paint_kind::CURRENT_COLOUR;
                        return paint;
                    }
                    constexpr std::string_view VAR_PREFIX = "var(--";
                    if (value.starts_with(VAR_PREFIX) && value.ends_with(")")) {
                        const usize nameLength = value.size() - VAR_PREFIX.size() - 1;
                        const std::string_view name = value.substr(VAR_PREFIX.size(), nameLength);
                        const std::optional<colour_token> token = find_colour_token(name);
                        if (!token.has_value()) {
                            return std::nullopt;
                        }
                        paint.kind = icon_paint_kind::TOKEN;
                        paint.token = *token;
                        return paint;
                    }
                    const std::optional<theme_colour> literal = parse_theme_colour(value);
                    if (!literal.has_value() || value.size() != 7) {
                        return std::nullopt;
                    }
                    paint.kind = icon_paint_kind::LITERAL;
                    paint.literal = *literal;
                    return paint;
                }

                /// <summary>
                /// "translate(x[ y]) scale(x[ y])" in any order and number; false on anything else.
                /// </summary>
                [[nodiscard]] static bool parse_transform(std::string_view value, affine &transform) {
                    usize cursor = 0;
                    affine combined = {};
                    bool any = false;
                    std::vector<f32> arguments = {};
                    while (true) {
                        while (cursor < value.size() && (is_space(value[cursor]) || value[cursor] == ',')) {
                            ++cursor;
                        }
                        if (cursor >= value.size()) {
                            break;
                        }
                        const usize open = value.find('(', cursor);
                        const usize close = value.find(')', cursor);
                        if (open == std::string_view::npos || close == std::string_view::npos || close < open) {
                            return false;
                        }
                        std::string_view name = value.substr(cursor, open - cursor);
                        while (!name.empty() && is_space(name.back())) {
                            name.remove_suffix(1);
                        }
                        const std::string_view inside = value.substr(open + 1, close - open - 1);
                        if (!parse_number_list(inside, arguments) || arguments.empty() || arguments.size() > 2) {
                            return false;
                        }
                        affine item = {};
                        if (name == "translate") {
                            item.offset = math::vec2(arguments[0], arguments.size() == 2 ? arguments[1] : 0.0f);
                        } else if (name == "scale") {
                            item.scale = math::vec2(arguments[0], arguments.size() == 2 ? arguments[1] : arguments[0]);
                        } else {
                            return false;
                        }
                        combined = combined.after(item);
                        any = true;
                        cursor = close + 1;
                    }
                    if (!any) {
                        return false;
                    }
                    transform = combined;
                    return true;
                }

                /// <summary>
                /// Reads child elements up to the closing tag of 'closing'; 'depth' is how many groups enclose them.
                /// </summary>
                void read_children(
                  std::string_view parentPath,
                  std::string_view closing,
                  const style_state &style,
                  const affine &transform,
                  usize depth
                ) {
                    std::vector<std::pair<std::string_view, usize>> counts = {};
                    while (!mStopped) {
                        skip_misc();
                        if (mStopped) {
                            return;
                        }
                        if (mCursor >= mText.size()) {
                            stop(std::string(parentPath), std::format("missing </{}>", closing));
                            return;
                        }
                        if (rest().starts_with("</")) {
                            mCursor += 2;
                            const std::string_view name = read_name();
                            skip_spaces();
                            if (name != closing || mCursor >= mText.size() || mText[mCursor] != '>') {
                                stop(std::string(parentPath), std::format("expected </{}>", closing));
                                return;
                            }
                            ++mCursor;
                            return;
                        }
                        if (mText[mCursor] != '<') {
                            const usize next = mText.find('<', mCursor);
                            problem(std::string(parentPath), "text content is not supported");
                            mCursor = next == std::string_view::npos ? mText.size() : next;
                            continue;
                        }
                        if (rest().starts_with("<!") || rest().starts_with("<?")) {
                            stop(
                              std::string(parentPath),
                              "doctypes, CDATA and processing instructions are not supported"
                            );
                            return;
                        }
                        ++mCursor;
                        const std::string_view name = read_name();
                        if (name.empty()) {
                            stop(std::string(parentPath), "expected an element name after '<'");
                            return;
                        }
                        // The sibling count below scans every earlier name, so the elements are bounded.
                        ++mElements;
                        if (mElements > ICON_MAX_ELEMENTS) {
                            stop(
                              std::string(parentPath),
                              std::format("the icon is too complex: more than {} elements", ICON_MAX_ELEMENTS)
                            );
                            return;
                        }
                        usize index = 0;
                        bool counted = false;
                        for (auto &[countedName, count] : counts) {
                            if (countedName == name) {
                                index = count;
                                ++count;
                                counted = true;
                            }
                        }
                        if (!counted) {
                            counts.emplace_back(name, 1);
                        }
                        const std::string path = std::format("{}.{}[{}]", parentPath, name, index);
                        read_element(path, name, style, transform, depth);
                    }
                }

                void read_element(
                  const std::string &path,
                  std::string_view name,
                  const style_state &inherited,
                  const affine &transform,
                  usize depth
                ) {
                    std::vector<attribute> attributes = {};
                    bool selfClosing = false;
                    if (!read_attributes(path, attributes, selfClosing)) {
                        return;
                    }
                    constexpr std::array<std::string_view, 7> SHAPES = {
                        "path", "rect", "circle", "ellipse", "line", "polyline", "polygon",
                    };
                    const bool group = name == "g";
                    const bool shape = contains_name(SHAPES, name);
                    if (!group && !shape) {
                        problem(path, std::format("unsupported element <{}>", name));
                        if (!selfClosing) {
                            skip_subtree(path, name);
                        }
                        return;
                    }
                    // Each group level is a recursion of read_children; skip_subtree walks the rest without one.
                    if (group && depth >= ICON_MAX_GROUP_DEPTH) {
                        problem(path, std::format("groups nested deeper than {}", ICON_MAX_GROUP_DEPTH));
                        if (!selfClosing) {
                            skip_subtree(path, name);
                        }
                        return;
                    }

                    style_state style = inherited;
                    affine local = transform;
                    std::vector<attribute> geometry = {};
                    for (const attribute &entry : attributes) {
                        if (apply_presentation(path, entry, style)) {
                            continue;
                        }
                        if (group && entry.name == "transform") {
                            affine parsed = {};
                            if (!parse_transform(entry.value, parsed)) {
                                problem(
                                  child_path(path, entry.name),
                                  "only translate(x y) and scale(x y) are supported"
                                );
                                continue;
                            }
                            local = transform.after(parsed);
                            continue;
                        }
                        if (shape && is_geometry_attribute(name, entry.name)) {
                            geometry.push_back(entry);
                            continue;
                        }
                        problem(child_path(path, entry.name), "unsupported attribute");
                    }

                    if (group) {
                        if (!selfClosing) {
                            read_children(path, name, style, local, depth + 1);
                        }
                        return;
                    }
                    if (!selfClosing) {
                        skip_misc();
                        const std::string closingTag = std::format("</{}", name);
                        if (!rest().starts_with(closingTag)) {
                            problem(path, std::format("<{}> takes no children", name));
                            skip_subtree(path, name);
                        } else {
                            mCursor += closingTag.size();
                            skip_spaces();
                            if (mCursor >= mText.size() || mText[mCursor] != '>') {
                                stop(path, std::format("expected </{}>", name));
                                return;
                            }
                            ++mCursor;
                        }
                    }
                    add_shape(path, name, geometry, style, local);
                }

                [[nodiscard]] static bool is_geometry_attribute(
                  std::string_view element,
                  std::string_view name
                ) noexcept {
                    if (element == "path") {
                        return name == "d";
                    }
                    if (element == "rect") {
                        return name == "x" || name == "y" || name == "width" || name == "height" || name == "rx" ||
                          name == "ry";
                    }
                    if (element == "circle") {
                        return name == "cx" || name == "cy" || name == "r";
                    }
                    if (element == "ellipse") {
                        return name == "cx" || name == "cy" || name == "rx" || name == "ry";
                    }
                    if (element == "line") {
                        return name == "x1" || name == "y1" || name == "x2" || name == "y2";
                    }
                    return name == "points";
                }

                /// <summary>
                /// Skips an unsupported element's content up to its matching closing tag.
                /// </summary>
                void skip_subtree(std::string_view path, std::string_view name) {
                    usize depth = 1;
                    while (depth > 0) {
                        const usize next = mText.find('<', mCursor);
                        if (next == std::string_view::npos) {
                            stop(std::string(path), std::format("missing </{}>", name));
                            return;
                        }
                        mCursor = next;
                        if (rest().starts_with("<!--")) {
                            skip_misc();
                            if (mStopped) {
                                return;
                            }
                            continue;
                        }
                        const bool closingTag = rest().starts_with("</");
                        mCursor += closingTag ? 2 : 1;
                        (void) read_name();
                        const usize end = mText.find('>', mCursor);
                        if (end == std::string_view::npos) {
                            stop(std::string(path), "a tag is not closed");
                            return;
                        }
                        const bool selfClosing = end > 0 && mText[end - 1] == '/';
                        mCursor = end + 1;
                        if (closingTag) {
                            --depth;
                        } else if (!selfClosing) {
                            ++depth;
                        }
                    }
                }

                [[nodiscard]] std::optional<f32> geometry_number(
                  const std::string &path,
                  const std::vector<attribute> &geometry,
                  std::string_view name,
                  std::optional<f32> fallback
                ) {
                    for (const attribute &entry : geometry) {
                        if (entry.name != name) {
                            continue;
                        }
                        const std::optional<f32> value = parse_single_number(entry.value);
                        if (!value.has_value()) {
                            problem(child_path(path, name), std::format("'{}' is not a number", entry.value));
                        }
                        return value;
                    }
                    return fallback;
                }

                void add_shape(
                  const std::string &path,
                  std::string_view name,
                  const std::vector<attribute> &geometry,
                  const style_state &style,
                  const affine &transform
                ) {
                    icon_element element = {};
                    element.fill = style.fill;
                    element.fillRule = style.fillRule;
                    element.stroke = style.stroke;
                    element.strokeWidth = style.strokeWidth * transform.width_scale();
                    element.cap = style.cap;
                    element.join = style.join;
                    element.dashes = style.dashes;
                    for (f32 &dash : element.dashes) {
                        dash *= transform.width_scale();
                    }
                    element.fillOpacity = style.opacity * style.fillOpacity;
                    element.strokeOpacity = style.opacity * style.strokeOpacity;
                    path_builder builder(element.path, transform, mLimits);
                    const usize problemsBefore = mResult.problems.size();
                    // A shape without a stroke has no stroke to bound: SVG's initial width of 1, scaled with its
                    // groups, would otherwise refuse a fill in a viewBox under 1 unit or in an enlarging group.
                    if (element.stroke.kind != icon_paint_kind::NONE) {
                        check_stroke(path, element);
                    }

                    if (name == "path") {
                        std::string_view data = {};
                        bool found = false;
                        for (const attribute &entry : geometry) {
                            if (entry.name == "d") {
                                data = entry.value;
                                found = true;
                            }
                        }
                        if (!found) {
                            problem(child_path(path, "d"), "missing: a path needs its data");
                            return;
                        }
                        const std::string failure = builder.parse(data);
                        if (!failure.empty()) {
                            problem(child_path(path, "d"), failure);
                        }
                    } else if (name == "rect") {
                        add_rect(path, geometry, builder);
                    } else if (name == "circle" || name == "ellipse") {
                        add_ellipse(path, name, geometry, builder);
                    } else if (name == "line") {
                        const std::optional<f32> x1 = geometry_number(path, geometry, "x1", 0.0f);
                        const std::optional<f32> y1 = geometry_number(path, geometry, "y1", 0.0f);
                        const std::optional<f32> x2 = geometry_number(path, geometry, "x2", 0.0f);
                        const std::optional<f32> y2 = geometry_number(path, geometry, "y2", 0.0f);
                        if (x1 && y1 && x2 && y2) {
                            builder.move_to(math::vec2(*x1, *y1));
                            builder.line_to(math::vec2(*x2, *y2));
                        }
                    } else {
                        add_points(path, name, geometry, builder);
                    }
                    // A path reports its failure through its data's message; the other shapes report it here.
                    const build_failure failure = builder.failure();
                    if (failure != build_failure::NONE && name != "path") {
                        problem(path, describe(failure));
                    }
                    if (failure == build_failure::TOO_MANY_COMMANDS) {
                        mStopped = true;
                        return;
                    }
                    if (mResult.problems.size() != problemsBefore || element.path.empty()) {
                        return;
                    }
                    mResult.value.elements.push_back(std::move(element));
                }

                /// <summary>
                /// Refuses a stroked shape whose stroke is wider than the viewBox's longer side or whose dash length
                /// overflowed under the transforms, so the mesher only meets sizes that fit the icon.
                /// </summary>
                void check_stroke(const std::string &path, const icon_element &element) {
                    f32 widest = std::numeric_limits<f32>::max();
                    if (mLimits.bounded) {
                        widest = std::max(mResult.value.viewBox.width(), mResult.value.viewBox.height());
                    }
                    if (!std::isfinite(element.strokeWidth) || element.strokeWidth > widest) {
                        problem(path, "the stroke is wider than the viewBox's longer side");
                    }
                    for (const f32 dash : element.dashes) {
                        if (!std::isfinite(dash)) {
                            problem(path, "a dash length is out of range");
                            return;
                        }
                    }
                }

                void add_rect(const std::string &path, const std::vector<attribute> &geometry, path_builder &builder) {
                    const std::optional<f32> x = geometry_number(path, geometry, "x", 0.0f);
                    const std::optional<f32> y = geometry_number(path, geometry, "y", 0.0f);
                    const std::optional<f32> width = geometry_number(path, geometry, "width", std::nullopt);
                    const std::optional<f32> height = geometry_number(path, geometry, "height", std::nullopt);
                    std::optional<f32> rx = geometry_number(path, geometry, "rx", std::nullopt);
                    std::optional<f32> ry = geometry_number(path, geometry, "ry", std::nullopt);
                    if (!width.has_value() || !height.has_value()) {
                        problem(path, "a rect needs width and height");
                        return;
                    }
                    if (!x || !y || *width < 0.0f || *height < 0.0f || (rx && *rx < 0.0f) || (ry && *ry < 0.0f)) {
                        problem(path, "a rect's size and radii must not be negative");
                        return;
                    }
                    if (*width == 0.0f || *height == 0.0f) {
                        return;     // SVG renders nothing for a rect without area
                    }
                    if (!rx.has_value()) {
                        rx = ry;
                    }
                    if (!ry.has_value()) {
                        ry = rx;
                    }
                    const f32 radiusX = std::min(rx.value_or(0.0f), *width * 0.5f);
                    const f32 radiusY = std::min(ry.value_or(0.0f), *height * 0.5f);
                    const f32 left = *x;
                    const f32 top = *y;
                    const f32 right = *x + *width;
                    const f32 bottom = *y + *height;
                    if (radiusX <= 0.0f || radiusY <= 0.0f) {
                        builder.move_to(math::vec2(left, top));
                        builder.line_to(math::vec2(right, top));
                        builder.line_to(math::vec2(right, bottom));
                        builder.line_to(math::vec2(left, bottom));
                        builder.close();
                        return;
                    }
                    const f32 handleX = radiusX * QUARTER_ARC_KAPPA;
                    const f32 handleY = radiusY * QUARTER_ARC_KAPPA;
                    // Radii of half the size (a pill) leave no straight edge on that axis: a zero-length line would
                    // repeat a point, which ImGui's strokes draw twice as wide.
                    const bool straightX = right - radiusX > left + radiusX;
                    const bool straightY = bottom - radiusY > top + radiusY;
                    builder.move_to(math::vec2(left + radiusX, top));
                    if (straightX) {
                        builder.line_to(math::vec2(right - radiusX, top));
                    }
                    builder.cubic_to(
                      math::vec2(right - radiusX + handleX, top),
                      math::vec2(right, top + radiusY - handleY),
                      math::vec2(right, top + radiusY)
                    );
                    if (straightY) {
                        builder.line_to(math::vec2(right, bottom - radiusY));
                    }
                    builder.cubic_to(
                      math::vec2(right, bottom - radiusY + handleY),
                      math::vec2(right - radiusX + handleX, bottom),
                      math::vec2(right - radiusX, bottom)
                    );
                    if (straightX) {
                        builder.line_to(math::vec2(left + radiusX, bottom));
                    }
                    builder.cubic_to(
                      math::vec2(left + radiusX - handleX, bottom),
                      math::vec2(left, bottom - radiusY + handleY),
                      math::vec2(left, bottom - radiusY)
                    );
                    if (straightY) {
                        builder.line_to(math::vec2(left, top + radiusY));
                    }
                    builder.cubic_to(
                      math::vec2(left, top + radiusY - handleY),
                      math::vec2(left + radiusX - handleX, top),
                      math::vec2(left + radiusX, top)
                    );
                    builder.close();
                }

                void add_ellipse(
                  const std::string &path,
                  std::string_view name,
                  const std::vector<attribute> &geometry,
                  path_builder &builder
                ) {
                    const std::optional<f32> cx = geometry_number(path, geometry, "cx", 0.0f);
                    const std::optional<f32> cy = geometry_number(path, geometry, "cy", 0.0f);
                    std::optional<f32> rx = std::nullopt;
                    std::optional<f32> ry = std::nullopt;
                    if (name == "circle") {
                        rx = geometry_number(path, geometry, "r", std::nullopt);
                        ry = rx;
                    } else {
                        rx = geometry_number(path, geometry, "rx", std::nullopt);
                        ry = geometry_number(path, geometry, "ry", std::nullopt);
                    }
                    if (!cx || !cy || !rx || !ry || *rx < 0.0f || *ry < 0.0f) {
                        problem(path, std::format("a {} needs non-negative radii", name));
                        return;
                    }
                    if (*rx == 0.0f || *ry == 0.0f) {
                        return;
                    }
                    const f32 handleX = *rx * QUARTER_ARC_KAPPA;
                    const f32 handleY = *ry * QUARTER_ARC_KAPPA;
                    const math::vec2 centre(*cx, *cy);
                    builder.move_to(centre + math::vec2(*rx, 0.0f));
                    builder.cubic_to(
                      centre + math::vec2(*rx, handleY),
                      centre + math::vec2(handleX, *ry),
                      centre + math::vec2(0.0f, *ry)
                    );
                    builder.cubic_to(
                      centre + math::vec2(-handleX, *ry),
                      centre + math::vec2(-*rx, handleY),
                      centre + math::vec2(-*rx, 0.0f)
                    );
                    builder.cubic_to(
                      centre + math::vec2(-*rx, -handleY),
                      centre + math::vec2(-handleX, -*ry),
                      centre + math::vec2(0.0f, -*ry)
                    );
                    builder.cubic_to(
                      centre + math::vec2(handleX, -*ry),
                      centre + math::vec2(*rx, -handleY),
                      centre + math::vec2(*rx, 0.0f)
                    );
                    builder.close();
                }

                void add_points(
                  const std::string &path,
                  std::string_view name,
                  const std::vector<attribute> &geometry,
                  path_builder &builder
                ) {
                    std::string_view text = {};
                    bool found = false;
                    for (const attribute &entry : geometry) {
                        if (entry.name == "points") {
                            text = entry.value;
                            found = true;
                        }
                    }
                    std::vector<f32> numbers = {};
                    if (!found || !parse_number_list(text, numbers) || numbers.size() < 4 || numbers.size() % 2 != 0) {
                        problem(child_path(path, "points"), "expected at least two coordinate pairs");
                        return;
                    }
                    builder.move_to(math::vec2(numbers[0], numbers[1]));
                    for (usize index = 2; index + 1 < numbers.size(); index += 2) {
                        builder.line_to(math::vec2(numbers[index], numbers[index + 1]));
                    }
                    if (name == "polygon") {
                        builder.close();
                    }
                }
        };
    }

    std::string to_string(const icon_problem &problem) {
        if (problem.path.empty()) {
            return problem.message;
        }
        return std::format("{}: {}", problem.path, problem.message);
    }

    icon_parse_result parse_icon_svg(std::string_view text) {
        icon_parse_result result = {};
        svg_reader reader(text, result);
        reader.read();
        return result;
    }
}
