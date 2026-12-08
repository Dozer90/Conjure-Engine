#include "conjure/testing/binding_exclusions.h"

#include "conjure/core/json/document.h"

#include <algorithm>
#include <format>
#include <string_view>
#include <utility>
#include <vector>

using namespace conjure;
using namespace conjure::testing;

binding_exclusion_list conjure::testing::read_binding_exclusions(const core::json::value &root) {
    binding_exclusion_list list = {};
    if (root["schema"].as_u64() != 1) {
        list.problems.emplace_back("\"schema\" is not 1");
    }
    const core::json::value entries = root["exclusions"];
    if (!entries.is_array()) {
        list.problems.emplace_back("\"exclusions\" is not an array");
        return list;
    }
    // Every named entry counts towards a repeat, also one left out for its reason.
    std::vector<bindings::native_function_id> named = {};
    for (const core::json::value entry : entries) {
        const std::string_view function = entry["function"].as_string();
        const std::string_view reason = entry["reason"].as_string();
        const bindings::native_function_id id = bindings::find_function(function);
        const bool known = id != bindings::native_function_id::COUNT;
        const bool repeated = known && std::find(named.begin(), named.end(), id) != named.end();
        if (known && !repeated) {
            named.push_back(id);
        }
        const bool explained = !reason.empty() && reason.find_first_of("\r\n") == std::string_view::npos;
        if (!known) {
            list.problems.push_back(std::format("'{}' names no native entry", function));
        } else if (repeated) {
            list.problems.push_back(std::format("'{}' is listed more than once", function));
        }
        if (!explained) {
            list.problems.push_back(std::format("'{}' needs a non-empty reason on one line", function));
        }
        if (!known || repeated || !explained) {
            continue;
        }
        binding_exclusion exclusion = {};
        exclusion.id = id;
        exclusion.function = std::string(function);
        exclusion.reason = std::string(reason);
        list.exclusions.push_back(std::move(exclusion));
    }
    return list;
}

core::result<binding_exclusion_list> conjure::testing::load_binding_exclusions(const std::filesystem::path &path) {
    CONJURE_TRY_ASSIGN(const core::json::document document, core::json::document::parse_file(path));
    return read_binding_exclusions(document.root());
}
