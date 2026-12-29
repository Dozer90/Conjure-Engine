#include "editor/kit/number_math.h"

#include <cctype>
#include <charconv>
#include <cmath>
#include <system_error>

namespace conjure::editor::kit::detail {

    namespace {

        /// <summary>
        /// The brackets that may lie within each other: far more than anyone types, and few enough for the stack
        /// whatever text is pasted.
        /// </summary>
        constexpr i32 MOST_BRACKETS = 64;

        [[nodiscard]] bool is_space(char character) noexcept {
            return std::isspace(static_cast<unsigned char>(character)) != 0;
        }

        /// <summary>
        /// True for what a number starts and ends with: a digit, or the point of ".5" and "5.". It keeps "inf" and
        /// "nan" out, which are values only on their own.
        /// </summary>
        [[nodiscard]] bool is_numeral(char character) noexcept {
            return character == '.' || std::isdigit(static_cast<unsigned char>(character)) != 0;
        }

        [[nodiscard]] std::string_view trimmed(std::string_view text) noexcept {
            while (!text.empty() && is_space(text.front())) {
                text.remove_prefix(1);
            }
            while (!text.empty() && is_space(text.back())) {
                text.remove_suffix(1);
            }
            return text;
        }

        /// <summary>
        /// Reads a sum from the left, a function for each strength of its signs. The text left is what is still to be
        /// read.
        /// </summary>
        class sum_reader final {
            private:
                std::string_view mText = {};
                std::string_view mUnit = {};
                f64 mOwn = 0.0;
                f64 mLimit = 0.0;
                i32 mBrackets = 0;          // open at this point
                bool mWorked = false;       // something was there to work out, so the text is more than a number

            public:
                sum_reader(std::string_view text, f64 own, std::string_view unit, f64 limit) noexcept
                    : mText(text), mUnit(unit), mOwn(own), mLimit(limit) {}

                [[nodiscard]] std::optional<f64> read() noexcept {
                    const std::optional<f64> result = sum();
                    skip_spaces();
                    if (!result.has_value() || !mText.empty() || !mWorked) {
                        return std::nullopt;
                    }
                    return *result + 0.0;       // adding zero turns the -0 of "0 * -2" into 0
                }

            private:
                void skip_spaces() noexcept {
                    while (!mText.empty() && is_space(mText.front())) {
                        mText.remove_prefix(1);
                    }
                }

                /// <summary>
                /// Takes the next character when it is one of these; otherwise nothing, and 0.
                /// </summary>
                [[nodiscard]] char take(std::string_view any) noexcept {
                    skip_spaces();
                    if (mText.empty() || any.find(mText.front()) == std::string_view::npos) {
                        return '\0';
                    }
                    const char taken = mText.front();
                    mText.remove_prefix(1);
                    return taken;
                }

                void skip_unit() noexcept {
                    std::string_view after = mText;
                    while (!after.empty() && is_space(after.front())) {
                        after.remove_prefix(1);
                    }
                    if (!mUnit.empty() && after.starts_with(mUnit)) {
                        after.remove_prefix(mUnit.size());
                        mText = after;
                    }
                }

                /// <summary>
                /// A value of the sum, none where it is not below the limit: past it, infinite or no number.
                /// </summary>
                [[nodiscard]] std::optional<f64> held(f64 value) const noexcept {
                    return std::abs(value) < mLimit ? std::optional<f64>(value) : std::nullopt;
                }

                [[nodiscard]] std::optional<f64> join(f64 left, char sign, std::optional<f64> right) noexcept {
                    mWorked = true;
                    if (!right.has_value()) {
                        return std::nullopt;
                    }
                    switch (sign) {
                        case '+':
                            return held(left + *right);
                        case '-':
                            return held(left - *right);
                        case '*':
                            return held(left * *right);
                        default:
                            return *right == 0.0 ? std::nullopt : held(left / *right);
                    }
                }

                [[nodiscard]] std::optional<f64> sum() noexcept {
                    std::optional<f64> left = product();
                    while (left.has_value()) {
                        const char sign = take("+-");
                        if (sign == '\0') {
                            break;
                        }
                        left = join(*left, sign, product());
                    }
                    return left;
                }

                [[nodiscard]] std::optional<f64> product() noexcept {
                    std::optional<f64> left = signed_value();
                    while (left.has_value()) {
                        const char sign = take("*/");
                        if (sign == '\0') {
                            break;
                        }
                        left = join(*left, sign, signed_value());
                    }
                    return left;
                }

                [[nodiscard]] std::optional<f64> signed_value() noexcept {
                    const char sign = take("+-");
                    const std::optional<f64> number = value();
                    return number.has_value() && sign == '-' ? std::optional<f64>(-*number) : number;
                }

                [[nodiscard]] std::optional<f64> value() noexcept {
                    if (take("(") != '\0') {
                        mWorked = true;
                        if (mBrackets == MOST_BRACKETS) {
                            return std::nullopt;
                        }
                        ++mBrackets;
                        const std::optional<f64> inner = sum();
                        --mBrackets;
                        return take(")") != '\0' ? inner : std::nullopt;
                    }
                    // take() has skipped the spaces before it.
                    if (mText.starts_with(OWN_VALUE)) {
                        mWorked = true;
                        mText.remove_prefix(OWN_VALUE.size());
                        skip_unit();
                        return held(mOwn);
                    }
                    if (mText.empty() || !is_numeral(mText.front())) {
                        return std::nullopt;
                    }
                    f64 number = 0.0;
                    const std::from_chars_result parsed =
                      std::from_chars(mText.data(), mText.data() + mText.size(), number);
                    if (parsed.ec != std::errc()) {
                        return std::nullopt;
                    }
                    mText.remove_prefix(static_cast<usize>(parsed.ptr - mText.data()));
                    skip_unit();
                    return held(number);
                }
        };
    }

    std::optional<f64> work_out(std::string_view text, f64 own, std::string_view unit, f64 limit) noexcept {
        return sum_reader(text, own, unit, limit).read();
    }

    bool is_own_value(std::string_view text) noexcept {
        return trimmed(text) == OWN_VALUE;
    }

    std::string_view without_unit(std::string_view text, std::string_view unit) noexcept {
        const std::string_view whole = trimmed(text);
        if (unit.empty() || !whole.ends_with(unit)) {
            return text;
        }
        const std::string_view number = trimmed(whole.substr(0, whole.size() - unit.size()));
        return !number.empty() && is_numeral(number.back()) ? number : text;
    }
}
