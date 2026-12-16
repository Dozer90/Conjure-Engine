#include "conjure/testing/doctest.h"
#include "ui_test_support.h"

#include "ui/capability_table.h"

#include "conjure/core/json/document.h"
#include "conjure/core/json/value.h"

#include <algorithm>
#include <array>
#include <string>
#include <string_view>
#include <vector>

// The interpreter's capability table (docs/design/19_ui_system.md 9.4) against the approved list a reviewer signs:
// a row added to the table without the list, or to the list without the table, fails here. The table names nothing
// of gameplay.

using namespace conjure;
using namespace conjure::ui;

namespace {

    /// <summary>
    /// One key of the approved list and the table rows it lists; expressionFunctions has no kind in this build.
    /// </summary>
    struct capability_key {
        std::string_view key = {};
        bool hasKind = false;
        detail::capability_kind kind = detail::capability_kind::ACTION;
    };

    constexpr std::array<capability_key, 5> CAPABILITY_TEST_KEYS = {{
      {"actions", true, detail::capability_kind::ACTION},
      {"converters", true, detail::capability_kind::CONVERTER},
      {"elementEvents", true, detail::capability_kind::ELEMENT_EVENT},
      {"expressionFunctions", false, detail::capability_kind::ACTION},
      {"services", true, detail::capability_kind::SERVICE},
    }};

    std::vector<std::string> capability_test_rows(const capability_key &key) {
        std::vector<std::string> names = {};
        if (!key.hasKind) {
            return names;
        }
        for (const detail::capability &row : detail::CAPABILITY_TABLE) {
            if (row.kind == key.kind) {
                names.emplace_back(row.name);
            }
        }
        std::sort(names.begin(), names.end());
        return names;
    }
}

TEST_SUITE("ui/boundary") {

    TEST_CASE("ui_boundary - capability table matches the approved list") {
        const core::result<core::json::document> approved =
          core::json::document::parse(ui::testing::read_fixture("capabilities.approved.json"));
        REQUIRE(approved.has_value());
        const core::json::value root = approved.value().root();
        REQUIRE(root.is_object());
        CHECK(root.size() == CAPABILITY_TEST_KEYS.size());

        usize listed = 0;
        for (const capability_key &key : CAPABILITY_TEST_KEYS) {
            CAPTURE(key.key);
            const core::json::value names = root[key.key];
            REQUIRE(names.is_array());
            std::vector<std::string> approvedNames = {};
            for (usize index = 0; index < names.size(); ++index) {
                approvedNames.emplace_back(names[index].as_string());
            }
            std::sort(approvedNames.begin(), approvedNames.end());
            CHECK(approvedNames == capability_test_rows(key));
            listed += approvedNames.size();
        }
        CHECK(listed == detail::CAPABILITY_TABLE.size());
    }

    TEST_CASE("ui_boundary - no capability names gameplay, an engine service or managed code") {
        constexpr std::array<std::string_view, 12> forbidden = {
          "entity", "component", "scene", "physics", "transform", "script", "csharp", "managed", "spawn", "file", "net",
          "audio",
        };
        for (const detail::capability &row : detail::CAPABILITY_TABLE) {
            CAPTURE(row.name);
            for (const std::string_view word : forbidden) {
                CHECK(row.name.find(word) == std::string_view::npos);
            }
        }
        static_assert(detail::admits(detail::capability_kind::ACTION, "emit"));
        static_assert(!detail::admits(detail::capability_kind::ACTION, "set"));
        static_assert(!detail::admits(detail::capability_kind::CONVERTER, "emit"));
    }
}
