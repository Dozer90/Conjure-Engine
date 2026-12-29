#pragma once

#include "conjure/editor/kit/colour_picker.h"
#include "conjure/editor/kit/fields.h"

#include <optional>
#include <span>
#include <string>
#include <string_view>

// The colour row shared by editor panels. The containing property owns the menu across both numbers and preview.
// A standalone kit field retains its own swatch menu.

namespace conjure::editor::kit::detail {

    [[nodiscard]] hsv_colour as_hsv(std::span<const f32> channels) noexcept;
    void set_hsv(std::span<f32> channels, hsv_colour hsv) noexcept;

    /// <summary>
    /// The colour as an "hsva" row shows it. Grey has no hue and black no saturation, so they take the ones given:
    /// those the row showed before.
    /// </summary>
    [[nodiscard]] hsv_colour as_hsv(std::span<const f32> channels, f32 hue, f32 saturation) noexcept;

    /// <summary>
    /// The hue and saturation the "hsva" row 'key' showed last in the current id scope (its value is left 0), and the
    /// ones it goes on from.
    /// </summary>
    [[nodiscard]] hsv_colour shown_hsv(std::string_view key);
    void show_hsv(std::string_view key, f32 hue, f32 saturation);

    /// <summary>
    /// Draws the chosen form with the usual preview. An empty form draws a standalone field.
    /// For a selection, pass picked to open even a mixed swatch and distinguish picker edits from text.
    /// </summary>
    [[nodiscard]] edit_result colour_row(
      std::string_view key,
      std::span<f32> channels,
      const colour_field_props &props,
      const std::optional<rect> &bounds,
      std::string_view form,
      bool *picked = nullptr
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
    /// Holds a channel's number to 0 to 1, unless the colour may be brighter than white ('hdr').
    /// </summary>
    void limit_channel(number_field_props &number, bool hdr) noexcept;

    /// <summary>
    /// Types a text into the number 'index' of a colour as the form shows it (an empty form: "rgba"), as its field
    /// does. False, with the channels left alone, when the field refuses it. 'shown' is the hue, saturation and value
    /// an "hsva" row shows, which hold the hue of a grey, and takes the ones it shows next; nullptr derives them from
    /// the colour.
    /// </summary>
    [[nodiscard]] bool type_channel(
      std::string_view form,
      std::span<f32> channels,
      usize index,
      std::string_view text,
      bool hdr,
      hsv_colour *shown = nullptr
    );

    /// <summary>
    /// The clipboard spelling of a colour. Packed forms copy an HDR preview at its hue.
    /// </summary>
    [[nodiscard]] std::string colour_text(std::span<const f32> channels, bool hdr, std::string_view form);

    /// <summary>
    /// Reads a colour, preserving omitted alpha, and optionally reports how many channels the text supplied.
    /// Nothing is written on failure.
    /// </summary>
    [[nodiscard]] bool read_colour(
      std::string_view text, std::span<f32> channels, bool hdr, usize *supplied = nullptr
    );
}
