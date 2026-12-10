#include "conjure/testing/doctest.h"

#include "conjure/testing/log_capture.h"

#include "conjure/core/log.h"
#include "conjure/ui/log_category.h"

#include <string_view>
#include <vector>

using namespace conjure;
using namespace conjure::ui;

TEST_SUITE("ui/log_category") {

    TEST_CASE("log_category - LOG_UI is registered as ui") {
        CHECK(std::string_view(LOG_UI.name()) == "ui");
        CHECK(core::log::find_category("ui") == &LOG_UI);
    }

    TEST_CASE("log_category - messages reach the sinks under the ui name") {
        testing::log_capture logs = {};
        CONJURE_LOG_INFO(LOG_UI, "document '{}' loaded", "test");
        CHECK(logs.contains(core::log_level::INFO, "document 'test' loaded"));
        const std::vector<testing::captured_log_entry> entries = logs.entries();
        REQUIRE(entries.size() == 1);
        CHECK(entries[0].category == "ui");
    }
}
