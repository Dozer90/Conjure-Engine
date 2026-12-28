#include "conjure/testing/doctest.h"

#include "ui/model/date_pattern.h"

#include "conjure/core/types.h"

#include <array>
#include <optional>
#include <string>
#include <string_view>

// The patterns of date, time and timespan arguments (docs/design/19_ui_system.md 12.9).

using namespace conjure;
using namespace conjure::ui::detail;

namespace {

    // "" for a right pattern, else "<code>@<offset>".
    [[nodiscard]] std::string verdict(const std::optional<date_pattern_problem> &problem) {
        return problem ? std::string(problem->code) + "@" + std::to_string(problem->offset) : std::string();
    }

    [[nodiscard]] std::string date(std::string_view pattern) {
        return verdict(check_date_pattern(pattern));
    }

    [[nodiscard]] std::string timespan(std::string_view pattern) {
        return verdict(check_timespan_pattern(pattern));
    }
}

TEST_CASE("date pattern - every field of 12.9, at every length it has") {
    constexpr std::array<std::string_view, 12> patterns = {
      "d MMM yyyy", "HH:mm", "d MMM yyyy, HH:mm", "EEEE d MMMM", "h:mm a", "yy-MM-dd", "yyyyyy", "HH:mm:ss.SSS",
      "d 'of' MMMM", "h 'o''clock'", "''yy", "d. M. y"
    };
    for (const std::string_view pattern : patterns) {
        CAPTURE(pattern);
        CHECK(date(pattern).empty());
    }
}

TEST_CASE("date pattern - an unknown letter, one too many and unfinished text are named with their offset") {
    CHECK(date("d MMM yyyy Q") == "UI_DATE_PATTERN@11");
    CHECK(date("dd/bb") == "UI_DATE_PATTERN@3");
    CHECK(date("ddd") == "UI_DATE_PATTERN@0");
    CHECK(date("d MMMMM") == "UI_DATE_PATTERN@2");
    CHECK(date("h aa") == "UI_DATE_PATTERN@2");
    CHECK(date("ss.SSSS") == "UI_DATE_PATTERN@3");
    CHECK(date("d 'of MMMM") == "UI_DATE_PATTERN@2");
    CHECK(date("d 'o''clock") == "UI_DATE_PATTERN@2");
    CHECK(date("'today'") == "UI_DATE_PATTERN@0");
    CHECK(date("--") == "UI_DATE_PATTERN@0");
    // Brackets mean nothing in a date, so they print.
    CHECK(date("[d]").empty());
}

TEST_CASE("date pattern - a named style and a skeleton need locale data") {
    for (const std::string_view pattern : {"short", "medium", "long", "full", "::yMMMd"}) {
        CAPTURE(pattern);
        CHECK(date(pattern) == "UI_DATE_STYLE_NEEDS_LOCALE@0");
    }
}

TEST_CASE("timespan pattern - fields and optional sections before the first field that always prints") {
    for (const std::string_view pattern : {"mm:ss", "[H:]mm:ss", "m:ss.SS", "[d 'd' ][HH:]mm", "s", "d' days'"}) {
        CAPTURE(pattern);
        CHECK(timespan(pattern).empty());
    }
    CHECK(timespan("y") == "UI_DATE_PATTERN@0");
    CHECK(timespan("M:ss") == "UI_DATE_PATTERN@0");
    CHECK(timespan("dd") == "UI_DATE_PATTERN@0");
    CHECK(timespan("mm:[ss]") == "UI_DATE_PATTERN@3");
    CHECK(timespan("[H:[m:]]ss") == "UI_DATE_PATTERN@3");
    CHECK(timespan("[H:mm:ss") == "UI_DATE_PATTERN@0");
    CHECK(timespan("[:]ss") == "UI_DATE_PATTERN@2");
    CHECK(timespan("ss]") == "UI_DATE_PATTERN@2");
    CHECK(timespan("[H:mm]") == "UI_DATE_PATTERN@0");
}
