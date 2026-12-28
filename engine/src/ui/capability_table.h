#pragma once

#include "conjure/core/types.h"

#include <array>
#include <string_view>

// The interpreter's capability table (docs/design/19_ui_system.md 9.4): everything a UI document can make the runtime
// do, closed and listed here. Actions a route runs (9.2), converters a binding applies (10.2), the element events a
// route listens to (7.3) and the presentation services the frontend reads; this build has no expression functions
// (10.3). Nothing in it names an entity, a component, a scene, physics, a C# member or an engine service: the frontend
// changes presentation and raises declared events, and gameplay decides what they mean.
//
// The code that runs each capability checks it here at compile time (static_assert(detail::admits(...))), so a new
// opcode does not build until it has its row, and tests/ui/test_capabilities.cpp diffs the table against
// tests/ui/data/capabilities.approved.json, so a new row fails until the approved list changes in the same commit,
// where review asks for its named use.

namespace conjure::ui::detail {

    /// <summary>
    /// What a capability is.
    /// </summary>
    enum class capability_kind : u8 {
        ACTION,             // a route's action (9.2)
        CONVERTER,          // a binding's converter (10.2)
        ELEMENT_EVENT,      // an element event a route listens to (7.3)
        SERVICE             // a presentation service the frontend reads (9.4)
    };

    /// <summary>
    /// One row: its kind and its name as documents and the approved list spell it.
    /// </summary>
    struct capability {
        capability_kind kind = capability_kind::ACTION;
        std::string_view name = {};
    };

    /// <summary>
    /// The table. Services: "document_assets" is the image and font assets the document itself names (their sizes
    /// and families); "glyph_lookup" is measuring and drawing text through the glyph pool.
    /// </summary>
    inline constexpr std::array<capability, 15> CAPABILITY_TABLE = {{
      {capability_kind::ACTION, "emit"},
      {capability_kind::ACTION, "show"},
      {capability_kind::ACTION, "push"},
      {capability_kind::ACTION, "hide"},
      {capability_kind::ACTION, "pop"},
      {capability_kind::ACTION, "back"},
      {capability_kind::ACTION, "set_state"},
      {capability_kind::CONVERTER, "fmt"},
      {capability_kind::CONVERTER, "ratio"},
      {capability_kind::CONVERTER, "select"},
      {capability_kind::ELEMENT_EVENT, "clicked"},
      {capability_kind::ELEMENT_EVENT, "value_changed"},
      {capability_kind::ELEMENT_EVENT, "user_value_edited"},
      {capability_kind::SERVICE, "document_assets"},
      {capability_kind::SERVICE, "glyph_lookup"},
    }};

    /// <summary>
    /// True when the table holds that row.
    /// </summary>
    [[nodiscard]] constexpr bool admits(capability_kind kind, std::string_view name) noexcept {
        for (const capability &row : CAPABILITY_TABLE) {
            if (row.kind == kind && row.name == name) {
                return true;
            }
        }
        return false;
    }
}
