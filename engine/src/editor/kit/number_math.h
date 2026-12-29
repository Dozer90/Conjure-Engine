#pragma once

#include "conjure/core/types.h"

#include <optional>
#include <string_view>

// Sums in number fields (docs/design/04b_editor_widget_kit.md 3.16.4): what a text such as "350 + 200" or
// "(— + 1) * 2" comes to. The fields read a plain number first, and turn to this only for a text that is none.

namespace conjure::editor::kit {
    struct number_field_props;
}

namespace conjure::editor::kit::detail {

    /// <summary>
    /// The dash (U+2014) that stands for the value the field holds. With several objects selected it is the own value
    /// of each, and it is what the edit of a field whose values differ starts from.
    /// </summary>
    inline constexpr std::string_view OWN_VALUE = "\xE2\x80\x94";

    /// <summary>
    /// Works a sum out: + - * / and brackets, * and / before + and -, left to right, with spaces anywhere between the
    /// numbers and the signs, at most one sign before a number or a bracket, and OWN_VALUE for 'own'. The field's own
    /// 'unit' may follow a number. 'limit' is how large the own value, a number and every step may be, itself not
    /// allowed. nullopt for a text that cannot be read, a division by zero, a step past the limit, and a text with
    /// nothing to work out: that one is the plain number's to read or to refuse. Allocates nothing.
    /// </summary>
    [[nodiscard]] std::optional<f64> work_out(
      std::string_view text,
      f64 own,
      std::string_view unit,
      f64 limit
    ) noexcept;

    /// <summary>
    /// True when the text says nothing but OWN_VALUE, spaces aside: the value stays as it is.
    /// </summary>
    [[nodiscard]] bool is_own_value(std::string_view text) noexcept;

    /// <summary>
    /// A number's text without the unit after it ("45°" gives "45"); any other text as it is.
    /// </summary>
    [[nodiscard]] std::string_view without_unit(std::string_view text, std::string_view unit) noexcept;

    /// <summary>
    /// What a number field holding 'own' holds once this text is committed in it: read, worked out, rounded and held
    /// within the limits of 'props' as the field does it (fields.cpp). A single counts as the decimal its field shows.
    /// nullopt where the field refuses the text. A row that edits several objects asks it for each of them.
    /// </summary>
    [[nodiscard]] std::optional<f64> typed_number(std::string_view text, f64 own, const number_field_props &props);
    [[nodiscard]] std::optional<f32> typed_number(std::string_view text, f32 own, const number_field_props &props);
    [[nodiscard]] std::optional<i64> typed_number(std::string_view text, i64 own, const number_field_props &props);
    [[nodiscard]] std::optional<u64> typed_number(std::string_view text, u64 own, const number_field_props &props);
}
