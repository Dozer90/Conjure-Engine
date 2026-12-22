#pragma once

#include "conjure/scripting/script_component.h"

#include "conjure/core/json/value.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"

#include <memory>

// A worker's script_component owns a parsed set, independent of the runtime. A main-thread copy
// (including a spawn) transfers its data into a new, ordinary set. See #362.

namespace conjure::scripting::detail {

    inline constexpr u32 PARSED_SET_BIT = 1u << (script_store::INDEX_BITS - 1);

    [[nodiscard]] constexpr bool is_parsed_set(u32 handle) noexcept {
        return (handle & PARSED_SET_BIT) != 0;
    }

    [[nodiscard]] std::shared_ptr<const script_set> find_parsed_set(u32 handle);
    [[nodiscard]] core::result<u32> read_parsed_set(u32 handle, const core::json::value &in);
    void release_parsed_set(u32 handle);
}
