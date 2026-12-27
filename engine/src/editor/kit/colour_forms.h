#pragma once

#include "conjure/editor/kit/fields.h"

#include <optional>
#include <span>
#include <string>
#include <string_view>

// The colour row shared by editor panels. The containing property owns the menu across both numbers and preview.
// A standalone kit field retains its own swatch menu.

namespace conjure::editor::kit::detail {

    /// <summary>
    /// Draws the chosen form with the usual preview. An empty form draws a standalone field.
    /// </summary>
    [[nodiscard]] edit_result colour_row(
      std::string_view key,
      std::span<f32> channels,
      const colour_field_props &props,
      const std::optional<rect> &bounds,
      std::string_view form
    );

    /// <summary>
    /// Draws an alternate form in the space before the preview. Only the visible channels are passed.
    /// </summary>
    [[nodiscard]] edit_result colour_values(
      std::string_view key,
      std::span<f32> channels,
      const colour_field_props &props,
      const rect &bounds,
      std::string_view form
    );

    /// <summary>
    /// The clipboard spelling of a colour. Packed forms copy an HDR preview at its hue.
    /// </summary>
    [[nodiscard]] std::string colour_text(std::span<const f32> channels, bool hdr, std::string_view form);

    /// <summary>
    /// Reads a colour into three or four channels, preserving omitted alpha. Nothing is written on failure.
    /// </summary>
    [[nodiscard]] bool read_colour(std::string_view text, std::span<f32> channels, bool hdr);
}
