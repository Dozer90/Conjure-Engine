#include "conjure/testing/doctest.h"

#include "conjure/testing/binding_exclusions.h"
#include "conjure/testing/temp_directory.h"

#include "conjure/bindings/call_counters.h"
#include "conjure/core/error.h"
#include "conjure/core/json/document.h"
#include "conjure/core/result.h"

#include <string>
#include <string_view>
#include <vector>

// binding_exclusions.h: the rules of tests/binding_exclusions.json that tests/bindings/test_call_counters.cpp (offline)
// and tests/downloaded/test_feature_test_scene.cpp (the scene run) apply through it.

using namespace conjure;
using namespace conjure::testing;

namespace {

    /// <summary>
    /// read_binding_exclusions of a document given as JSON text, which must parse.
    /// </summary>
    [[nodiscard]] binding_exclusion_list read_text(std::string_view text) {
        const core::result<core::json::document> document = core::json::document::parse(text);
        REQUIRE_MESSAGE(document.has_value(), describe_error(document));
        return read_binding_exclusions(document.value().root());
    }
}

TEST_SUITE("testing/binding_exclusions") {

    TEST_CASE("binding_exclusions - an empty list and valid entries keep the rules") {
        SUBCASE("an empty list") {
            const binding_exclusion_list list = read_text(R"({"schema": 1, "exclusions": []})");
            CHECK(list.valid());
            CHECK(list.exclusions.empty());
        }
        SUBCASE("two entries, kept in document order with their id and reason") {
            const binding_exclusion_list list = read_text(
              R"({"schema": 1, "exclusions": [{"function": "transform_set_local", "reason": "covered elsewhere"},)"
              R"( {"function": "log_write", "reason": "a second"}]})"
            );
            CHECK(list.valid());
            REQUIRE(list.exclusions.size() == 2);
            CHECK(list.exclusions[0].id == bindings::native_function_id::transform_set_local);
            CHECK(list.exclusions[0].function == "transform_set_local");
            CHECK(list.exclusions[0].reason == "covered elsewhere");
            CHECK(list.exclusions[1].id == bindings::native_function_id::log_write);
        }
    }

    TEST_CASE("binding_exclusions - a stale name, a repeat and a missing or multi-line reason are problems") {
        SUBCASE("a schema other than 1 is reported and the entries are still read") {
            const binding_exclusion_list list =
              read_text(R"({"schema": 2, "exclusions": [{"function": "log_write", "reason": "kept"}]})");
            REQUIRE(list.problems.size() == 1);
            CHECK(list.problems[0] == "\"schema\" is not 1");
            CHECK(list.exclusions.size() == 1);
        }
        SUBCASE("no exclusions array") {
            const binding_exclusion_list list = read_text(R"({"schema": 1, "exclusions": {}})");
            REQUIRE(list.problems.size() == 1);
            CHECK(list.problems[0] == "\"exclusions\" is not an array");
            CHECK(list.exclusions.empty());
        }
        SUBCASE("a stale name") {
            const binding_exclusion_list list =
              read_text(R"({"schema": 1, "exclusions": [{"function": "no_such_entry", "reason": "gone"}]})");
            REQUIRE(list.problems.size() == 1);
            CHECK(list.problems[0] == "'no_such_entry' names no native entry");
            CHECK(list.exclusions.empty());
        }
        SUBCASE("a repeated name keeps the first entry") {
            const binding_exclusion_list list = read_text(
              R"({"schema": 1, "exclusions": [{"function": "log_write", "reason": "a"},)"
              R"( {"function": "log_write", "reason": "b"}]})"
            );
            REQUIRE(list.problems.size() == 1);
            CHECK(list.problems[0] == "'log_write' is listed more than once");
            REQUIRE(list.exclusions.size() == 1);
            CHECK(list.exclusions[0].reason == "a");
        }
        SUBCASE("a name repeated after an entry left out for its reason is still a repeat") {
            const binding_exclusion_list list = read_text(
              R"({"schema": 1, "exclusions": [{"function": "log_write", "reason": ""},)"
              R"( {"function": "log_write", "reason": "b"}]})"
            );
            REQUIRE(list.problems.size() == 2);
            CHECK(list.problems[0] == "'log_write' needs a non-empty reason on one line");
            CHECK(list.problems[1] == "'log_write' is listed more than once");
            CHECK(list.exclusions.empty());
        }
        SUBCASE("a missing, an empty and a multi-line reason") {
            const binding_exclusion_list list = read_text(
              R"({"schema": 1, "exclusions": [{"function": "log_write"},)"
              R"( {"function": "transform_set_local", "reason": ""},)"
              R"( {"function": "transform_get_local", "reason": "first\nsecond"},)"
              R"( {"function": "entity_get_parent", "reason": "first\rsecond"}]})"
            );
            REQUIRE(list.problems.size() == 4);
            CHECK(list.problems[0] == "'log_write' needs a non-empty reason on one line");
            CHECK(list.problems[1] == "'transform_set_local' needs a non-empty reason on one line");
            CHECK(list.problems[2] == "'transform_get_local' needs a non-empty reason on one line");
            CHECK(list.problems[3] == "'entity_get_parent' needs a non-empty reason on one line");
            CHECK(list.exclusions.empty());
        }
    }

    TEST_CASE("binding_exclusions - load_binding_exclusions reads a file and fails on a missing or broken one") {
        const temp_directory scratch("binding_exclusions");
        SUBCASE("a file that keeps the rules") {
            CONJURE_REQUIRE_OK(scratch.write_text(
              "exclusions.json",
              R"({"schema": 1, "exclusions": [{"function": "log_write", "reason": "covered elsewhere"}]})"
            ));
            const core::result<binding_exclusion_list> list = load_binding_exclusions(scratch.file("exclusions.json"));
            CONJURE_REQUIRE_OK(list);
            CHECK(list.value().valid());
            REQUIRE(list.value().exclusions.size() == 1);
            CHECK(list.value().exclusions[0].id == bindings::native_function_id::log_write);
        }
        SUBCASE("a file that breaks a rule succeeds with its problems") {
            CONJURE_REQUIRE_OK(scratch.write_text("exclusions.json", R"({"schema": 3, "exclusions": []})"));
            const core::result<binding_exclusion_list> list = load_binding_exclusions(scratch.file("exclusions.json"));
            CONJURE_REQUIRE_OK(list);
            CHECK_FALSE(list.value().valid());
        }
        SUBCASE("a missing file and a file that is not JSON are errors") {
            CHECK_FALSE(load_binding_exclusions(scratch.file("missing.json")).has_value());
            CONJURE_REQUIRE_OK(scratch.write_text("broken.json", "{\"schema\": 1,"));
            CHECK_FALSE(load_binding_exclusions(scratch.file("broken.json")).has_value());
        }
    }
}
