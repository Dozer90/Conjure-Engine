#pragma once

#include "conjure/core/types.h"

#include <optional>
#include <string>
#include <string_view>

// The patterns of the `date`, `time` and `timespan` message arguments (docs/design/19_ui_system.md 12.9), checked when
// a message is imported.

namespace conjure::ui::detail {

    /// <summary>
    /// What is wrong with a pattern: UI_DATE_PATTERN or UI_DATE_STYLE_NEEDS_LOCALE, and where.
    /// </summary>
    struct date_pattern_problem {
        std::string_view code = {};
        usize offset = 0;                   // in bytes, from the pattern's start
        std::string message = {};
    };

    /// <summary>
    /// Checks a pattern of `date` or `time`: the letters y, M, d, E, a, H, h, m, s and S, each at most as often in a
    /// row as it has forms, and text in apostrophes. A named style ("short") and a skeleton ("::yMd") need locale
    /// data. Nothing for a pattern that is right.
    /// </summary>
    [[nodiscard]] std::optional<date_pattern_problem> check_date_pattern(std::string_view pattern);

    /// <summary>
    /// Checks a pattern of `timespan`: the letters d, H, m, s and S, text in apostrophes, and optional sections in
    /// brackets before the first field outside one. Nothing for a pattern that is right.
    /// </summary>
    [[nodiscard]] std::optional<date_pattern_problem> check_timespan_pattern(std::string_view pattern);
}
