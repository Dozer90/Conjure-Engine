#include "conjure/testing/doctest.h"

#include "conjure/testing/log_capture.h"

#include "conjure/core/log.h"
#include "conjure/text/log_category.h"

#include <string_view>
#include <vector>

using namespace conjure;
using namespace conjure::text;

TEST_SUITE("text/log_category") {

    TEST_CASE("log_category - LOG_TEXT is registered as text") {
        CHECK(std::string_view(LOG_TEXT.name()) == "text");
        CHECK(core::log::find_category("text") == &LOG_TEXT);
    }

    TEST_CASE("log_category - messages reach the sinks under the text name") {
        testing::log_capture logs = {};
        CONJURE_LOG_INFO(LOG_TEXT, "font '{}' read", "test");
        CHECK(logs.contains(core::log_level::INFO, "font 'test' read"));
        const std::vector<testing::captured_log_entry> entries = logs.entries();
        REQUIRE(entries.size() == 1);
        CHECK(entries[0].category == "text");
    }
}
