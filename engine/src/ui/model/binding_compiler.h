#pragma once

#include "document.h"
#include "json_reader.h"
#include "program.h"

#include "conjure/core/types.h"

#include <span>
#include <string>
#include <string_view>
#include <vector>

// Bindings (docs/design/19_ui_system.md 10.1, 10.2, 10.10): the compiler that type-checks a document's `bindings`
// against its contract and nodes, and the converters' arithmetic, which the runtime's step 4.2 calls.

namespace conjure::ui::detail {

    /// <summary>
    /// Compiles the `bindings` array into the document's program (its contract and nodes already read) and builds the
    /// reverse index. Every problem is reported through 'reader'; a pattern with a date, a time or a timespan is
    /// checked (12.9) and set aside in 'later'.
    /// </summary>
    void compile_bindings(
      json_reader &reader,
      const json_member &bindings,
      parsed_document &document
    );

    /// <summary>
    /// The kind a node property takes (node_property's comments).
    /// </summary>
    [[nodiscard]] program_kind node_property_kind(node_property property) noexcept;

    /// <summary>
    /// Writes 'value' through a compiled `fmt` pattern into 'out' (cleared first; its capacity is kept, so a warm
    /// buffer allocates nothing). `{0}` is the value as written: true or false, a decimal integer, a FLOAT in its
    /// shortest round-trip form, the text. `{0, number}` groups the integer digits in threes with ',' and rounds a
    /// FLOAT to at most three decimals, trailing zeros removed.
    /// </summary>
    void format_bool(std::span<const format_segment> format, bool value, std::string &out);
    void format_int(std::span<const format_segment> format, i32 value, std::string &out);
    void format_float(std::span<const format_segment> format, f32 value, std::string &out);
    void format_text(std::span<const format_segment> format, std::string_view value, std::string &out);

    /// <summary>
    /// `ratio`: value / maximum clamped to 0..1; 0 when the maximum is not above 0 or either is not finite.
    /// </summary>
    [[nodiscard]] f32 apply_ratio(f32 value, f32 maximum) noexcept;
}
