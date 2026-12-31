#pragma once

#include "conjure/core/json/value.h"
#include "conjure/core/types.h"

#include <compare>
#include <string>
#include <string_view>

namespace conjure::scene::detail {

    /// <summary>
    /// Four views of one component or entry. The previous change stays when its result still matches now.
    /// </summary>
    struct prefab_values {
        core::json::value now = {};
        core::json::value inner = {};
        core::json::value old = {};
        core::json::value replay = {};

        [[nodiscard]] prefab_values member(std::string_view name) const {
            return {now[name], inner[name], old[name], replay[name]};
        }
    };

    /// <summary>
    /// Count equal keys in the inner list before removing any entries. The first occurrence is zero.
    /// </summary>
    struct prefab_list_key {
        std::string key = {};
        u64 nth = 0;

        [[nodiscard]] auto operator<=>(const prefab_list_key &) const = default;
    };
}
