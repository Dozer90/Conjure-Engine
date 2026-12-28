#pragma once

#include "conjure/core/reflect/type_info.h"

#include <string>

namespace conjure::core::reflect::detail {
    /// <summary>
    /// Describes the first difference after has_same_layout refuses a new description.
    /// </summary>
    [[nodiscard]] std::string layout_difference(const type_info &previous, const type_info &incoming);
}
