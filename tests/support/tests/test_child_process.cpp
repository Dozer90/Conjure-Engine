#include "conjure/testing/doctest.h"

#include "conjure/testing/child_process.h"
#include "conjure/testing/temp_directory.h"

#include "conjure/core/clock.h"
#include "conjure/core/process.h"

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

using namespace conjure;
using namespace conjure::core;
using namespace conjure::testing;

namespace {
    // Long enough for any child start; the cases that expect an early answer check it came well before this.
    constexpr f64 WAIT_TIMEOUT_SECONDS = 60.0;

    // conjure_support_child running a case that passes and exits at once, creating no marker.
    process_desc short_child() {
        process_desc desc = {};
        desc.executable = CONJURE_SUPPORT_CHILD_PATH;
        desc.arguments = {"-tc=support_child - passes"};
        return desc;
    }

    // Folder names in UTF-8: one with a Latin-1 letter (e acute) and one CJK character (U+6F22). A narrow
    // conversion in the active code page spells the first differently and cannot spell the second.
    constexpr std::string_view LATIN_FOLDER_UTF8 = "r\xC3\xA9sum\xC3\xA9";
    constexpr std::string_view CJK_FOLDER_UTF8 = "\xE6\xBC\xA2";

    std::filesystem::path path_from_utf8(std::string_view text) {
        return std::filesystem::path(std::u8string(text.begin(), text.end()));
    }

    std::filesystem::path non_ascii_root() {
        return path_from_utf8(LATIN_FOLDER_UTF8) / path_from_utf8(CJK_FOLDER_UTF8);
    }

    // The UTF-8 bytes of non_ascii_root() / 'name', spelt out rather than converted.
    std::string utf8_below_root(std::string_view name) {
        const char separator = static_cast<char>(std::filesystem::path::preferred_separator);
        return std::string(LATIN_FOLDER_UTF8) + separator + std::string(CJK_FOLDER_UTF8) + separator
          + std::string(name);
    }
}

TEST_SUITE("testing/child_process") {

    TEST_CASE("child_process - utf8_argument spells a path in UTF-8") {
        CHECK(utf8_argument(std::filesystem::path("plain/name.txt")) == "plain/name.txt");
        CHECK(utf8_argument(path_from_utf8(LATIN_FOLDER_UTF8)) == LATIN_FOLDER_UTF8);
        CHECK(utf8_argument(path_from_utf8(CJK_FOLDER_UTF8)) == CJK_FOLDER_UTF8);
    }

    TEST_CASE("regression - code sweep W3-SCL-L2 lock_hold_desc passes its paths in UTF-8") {
        // The module suite's copy passed std::filesystem::path::string(), the active code page on Windows, while
        // core::process converts its executable and arguments from UTF-8: a lock path under a non-ASCII folder
        // reached the child garbled (or threw when the code page could not spell it).
        const process_desc desc = lock_hold_desc(
          non_ascii_root() / "child.exe",
          non_ascii_root() / "instance.lock",
          non_ascii_root() / "ready",
          non_ascii_root() / "release"
        );
        CHECK(desc.executable == utf8_below_root("child.exe"));
        REQUIRE(desc.arguments.size() == 4);
        CHECK(desc.arguments[0] == "lock-hold");
        CHECK(desc.arguments[1] == utf8_below_root("instance.lock"));
        CHECK(desc.arguments[2] == utf8_below_root("ready"));
        CHECK(desc.arguments[3] == utf8_below_root("release"));
    }

    TEST_CASE("child_process - wait_for_marker is true once the marker exists") {
        const temp_directory directory("child_process_marker");
        CONJURE_REQUIRE_OK(directory.write_text("ready", ""));
        result<process> child = process::start(short_child());
        CONJURE_REQUIRE_OK(child);

        CHECK(wait_for_marker(directory.file("ready"), *child, WAIT_TIMEOUT_SECONDS));
        const result<process_result> finished = child->wait();
        CONJURE_REQUIRE_OK(finished);
        CHECK(finished->exitCode == 0);
    }

    TEST_CASE("child_process - wait_for_marker is false as soon as the child exits without the marker") {
        const temp_directory directory("child_process_no_marker");
        result<process> child = process::start(short_child());
        CONJURE_REQUIRE_OK(child);

        const u64 start = ticks_now();
        CHECK_FALSE(wait_for_marker(directory.file("ready"), *child, WAIT_TIMEOUT_SECONDS));
        CHECK(seconds_since(start) < WAIT_TIMEOUT_SECONDS / 2.0);
        CHECK_FALSE(child->is_running());
        const result<process_result> finished = child->wait();
        CONJURE_REQUIRE_OK(finished);
        CHECK(finished->exitCode == 0);
    }

    TEST_CASE("child_process - seconds_since counts up from a tick reading") {
        const u64 start = ticks_now();
        const f64 first = seconds_since(start);
        CHECK(first >= 0.0);
        CHECK(seconds_since(start) >= first);
    }
}
