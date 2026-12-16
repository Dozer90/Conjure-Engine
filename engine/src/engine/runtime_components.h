#pragma once

#include "conjure/core/runtime_loading.h"

#include <array>
#include <string_view>

// The runtime components the engine loads itself (docs/design/19_ui_system.md 12.1.15). Each is a shared library built
// beside conjure_runtime that links no engine code; a run from sources loads every row at startup, a cooked game only
// the rows its project.json lists, and an export ships a row's library only when its cook needs the component. The
// component's name (core::runtime_component_name) is the id an export inspector gives, and the build writes the
// component's licence notices beside the runtime as THIRD_PARTY_NOTICES.<id>.txt.

namespace conjure::engine::detail {

    struct runtime_component_row {
        core::runtime_component component = core::runtime_component::COUNT;
        std::string_view library = {};          // undecorated: core::dynamic_library::decorate_name gives the file
    };

    inline constexpr std::array<runtime_component_row, 1> RUNTIME_COMPONENT_TABLE = {{
        {core::runtime_component::FREETYPE, "conjure_freetype"},
    }};
}
