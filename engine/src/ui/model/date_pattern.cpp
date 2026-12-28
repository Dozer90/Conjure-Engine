#include "date_pattern.h"

#include <algorithm>
#include <array>
#include <format>
#include <limits>
#include <span>
#include <utility>

namespace conjure::ui::detail {

    namespace {

        // A field letter and how often it may stand in a row.
        struct date_letter {
            char letter = '\0';
            usize most = 0;
        };

        constexpr std::array<date_letter, 10> DATE_LETTERS = {{
          {'y', std::numeric_limits<usize>::max()}, {'M', 4}, {'d', 2}, {'E', 4}, {'a', 1}, {'H', 2}, {'h', 2},
          {'m', 2}, {'s', 2}, {'S', 3},
        }};
        constexpr std::array<date_letter, 5> TIMESPAN_LETTERS = {{
          {'d', 1}, {'H', 2}, {'m', 2}, {'s', 2}, {'S', 3},
        }};
        constexpr std::array<std::string_view, 4> DATE_STYLES = {"short", "medium", "long", "full"};

        [[nodiscard]] constexpr bool is_pattern_letter(char character) noexcept {
            return (character >= 'a' && character <= 'z') || (character >= 'A' && character <= 'Z');
        }

        /// <summary>
        /// Reads one pattern from its start to its end or its first problem.
        /// </summary>
        class pattern_checker {
            private:
                std::string_view mPattern = {};
                std::span<const date_letter> mLetters = {};
                bool mSections = false;                             // '[' and ']' hold optional sections
                usize mAt = 0;
                std::optional<usize> mSection = std::nullopt;       // where the open section starts
                bool mSectionField = false;
                bool mRequired = false;                             // a field outside every section was read

            public:
                pattern_checker(std::string_view pattern, std::span<const date_letter> letters, bool sections) :
                    mPattern(pattern),
                    mLetters(letters),
                    mSections(sections) {}

            public:
                [[nodiscard]] std::optional<date_pattern_problem> check() {
                    while (mAt < mPattern.size()) {
                        const char character = mPattern[mAt];
                        std::optional<date_pattern_problem> found = std::nullopt;
                        if (character == '\'') {
                            found = read_text();
                        } else if (mSections && character == '[') {
                            found = open_section();
                        } else if (mSections && character == ']') {
                            found = close_section();
                        } else if (is_pattern_letter(character)) {
                            found = read_field(character);
                        } else {
                            ++mAt;      // prints as written
                        }
                        if (found) {
                            return found;
                        }
                    }
                    if (mSection) {
                        return problem(*mSection, "the optional section has no end");
                    }
                    if (!mRequired) {
                        return problem(0, "the pattern has no field that always prints");
                    }
                    return std::nullopt;
                }

            private:
                [[nodiscard]] static date_pattern_problem problem(usize offset, std::string message) {
                    return {.code = "UI_DATE_PATTERN", .offset = offset, .message = std::move(message)};
                }

                [[nodiscard]] std::optional<date_pattern_problem> read_text() {
                    const usize start = mAt++;
                    if (mAt < mPattern.size() && mPattern[mAt] == '\'') {
                        ++mAt;          // two apostrophes print one
                        return std::nullopt;
                    }
                    while (mAt < mPattern.size()) {
                        if (mPattern[mAt] != '\'') {
                            ++mAt;
                        } else if (mAt + 1 < mPattern.size() && mPattern[mAt + 1] == '\'') {
                            mAt += 2;
                        } else {
                            ++mAt;
                            return std::nullopt;
                        }
                    }
                    return problem(start, "the text in apostrophes has no end");
                }

                [[nodiscard]] std::optional<date_pattern_problem> open_section() {
                    if (mSection) {
                        return problem(mAt, "an optional section holds no other one");
                    }
                    if (mRequired) {
                        return problem(mAt, "an optional section comes before the first field that always prints");
                    }
                    mSection = mAt++;
                    mSectionField = false;
                    return std::nullopt;
                }

                [[nodiscard]] std::optional<date_pattern_problem> close_section() {
                    if (!mSection || !mSectionField) {
                        return problem(mAt, "an optional section is '[', at least one field, then ']'");
                    }
                    mSection = std::nullopt;
                    ++mAt;
                    return std::nullopt;
                }

                [[nodiscard]] std::optional<date_pattern_problem> read_field(char letter) {
                    const auto known = std::find_if(
                      mLetters.begin(),
                      mLetters.end(),
                      [letter](const date_letter &entry) { return entry.letter == letter; }
                    );
                    if (known == mLetters.end()) {
                        return problem(mAt, std::format("'{}' is not a field; text stands in apostrophes", letter));
                    }
                    const usize end = std::min(mPattern.find_first_not_of(letter, mAt), mPattern.size());
                    if (end - mAt > known->most) {
                        return problem(mAt, std::format("'{}' stands at most {} times in a row", letter, known->most));
                    }
                    mAt = end;
                    mSectionField = true;
                    mRequired = mRequired || !mSection;
                    return std::nullopt;
                }
        };
    }

    std::optional<date_pattern_problem> check_date_pattern(std::string_view pattern) {
        const bool style = std::find(DATE_STYLES.begin(), DATE_STYLES.end(), pattern) != DATE_STYLES.end();
        if (style || pattern.starts_with("::")) {
            return date_pattern_problem{
              .code = "UI_DATE_STYLE_NEEDS_LOCALE",
              .offset = 0,
              .message = std::format("'{}' needs locale data; write the fields out, as in \"d MMM yyyy\"", pattern),
            };
        }
        return pattern_checker(pattern, DATE_LETTERS, false).check();
    }

    std::optional<date_pattern_problem> check_timespan_pattern(std::string_view pattern) {
        return pattern_checker(pattern, TIMESPAN_LETTERS, true).check();
    }
}
