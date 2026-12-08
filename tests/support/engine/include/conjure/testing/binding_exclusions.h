#pragma once

#include "conjure/bindings/call_counters.h"
#include "conjure/core/json/value.h"
#include "conjure/core/result.h"

#include <filesystem>
#include <string>
#include <vector>

// The rules of tests/binding_exclusions.json (docs/design/15_bindings.md 10, 08_testing.md 7.2), in one place for the
// two tests that apply them: the offline check in tests/bindings/test_call_counters.cpp and the feature_test scene run
// in tests/downloaded/test_feature_test_scene.cpp. The document is {"schema": 1, "exclusions": [{"function",
// "reason"}]}: each entry names a native entry the scene run may leave uncalled, once, with a non-empty reason on one
// line.
//
//   const core::result<binding_exclusion_list> list = load_binding_exclusions(path);
//   CONJURE_REQUIRE_OK(list);
//   for (const std::string &problem : list.value().problems) {
//       FAIL_CHECK(problem);
//   }

namespace conjure::testing {

    /// <summary>
    /// One entry of the document that keeps every rule.
    /// </summary>
    struct binding_exclusion {
        bindings::native_function_id id = bindings::native_function_id::COUNT;
        std::string function = {};
        std::string reason = {};
    };

    /// <summary>
    /// What read_binding_exclusions finds: the entries that keep every rule, in document order, and one message per
    /// broken rule ("\"schema\" is not 1", "\"exclusions\" is not an array", "'<name>' names no native entry",
    /// "'<name>' is listed more than once", "'<name>' needs a non-empty reason on one line"). An entry that breaks a
    /// rule is left out of 'exclusions'.
    /// </summary>
    struct binding_exclusion_list {
        std::vector<binding_exclusion> exclusions = {};
        std::vector<std::string> problems = {};

        /// <summary>
        /// True when the document keeps every rule.
        /// </summary>
        [[nodiscard]] bool valid() const noexcept {
            return problems.empty();
        }
    };

    /// <summary>
    /// Applies the rules to a parsed document: "schema" must be 1, "exclusions" an array (without one no entry is
    /// read), and each entry's "function" must name a native entry (bindings::find_function) not named before, with a
    /// "reason" that is not empty and holds no line break. Every broken rule is reported, the schema's included, and
    /// the entries that keep the rules are still returned.
    /// </summary>
    [[nodiscard]] binding_exclusion_list read_binding_exclusions(const core::json::value &root);

    /// <summary>
    /// read_binding_exclusions of a file. An error only when the file cannot be read or is not JSON; a document that
    /// breaks a rule succeeds with its problems listed.
    /// </summary>
    [[nodiscard]] core::result<binding_exclusion_list> load_binding_exclusions(const std::filesystem::path &path);
}
