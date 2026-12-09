#pragma once

#include "conjure/editor/kit/fields.h"
#include "conjure/editor/kit/layout.h"
#include "conjure/editor/kit/paint.h"
#include "conjure/editor/kit/tokens.h"
#include "conjure/editor/kit/widget.h"
#include "conjure/editor/theme.h"

#include "conjure/core/api.h"
#include "conjure/core/math.h"
#include "conjure/core/types.h"

#include <array>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

// The kit's colour editors (docs/design/04b_editor_widget_kit.md 3.16.4, phase 4): the colour picker a colour swatch
// opens (fields.h), and the gradient stop editor of the Theme editor's chrome fills.
//
// The colour picker edits a colour live: a saturation and value area under the hue, a hue strip, an alpha strip, the
// colour before the edit and now as two chips (a press on the before chip puts it back), its hex and its channels. It
// works on 8-bit sRGB colours (a theme's) and on float channels (a component's vec3 or vec4 colour), the latter past
// 1 where the field allows (HDR): the area then keeps the colour's intensity, its largest channel, and edits the hue,
// saturation and value of the colour divided by it. A drag on the area or a strip is one edit: started at its first
// change, changed every frame it moves the colour, committed at the release, or cancelled when it ends where it
// started, or on Escape, which puts the colour the drag started from back (as a number field's drag). The picker keeps
// its hue and saturation across frames, so a grey (no saturation) or black (no value) keeps the hue it was dragged to.
//
// The gradient stop editor shows a gradient (2 to 4 stops of a linear fill, 2 to 3 of a radial one) as a bar with a
// handle per stop under it: a press on a handle selects its stop, a drag past ImGui's drag threshold moves it between
// its neighbours (by as far as the pointer went, so a press off the stop's centre never moves it), a press on the bar
// away from the handles adds a stop there in the gradient's colour at that place, Insert on a handle adds one halfway
// to its neighbour, and the selected stop's colour (a swatch that opens the picker), position and remove button sit
// under the bar.
//
// Main thread, inside an ImGui frame and window, with a current kit context. Steady frames allocate nothing.

namespace conjure::editor::kit {

    /*-----------------------------------------------------------------------*/
    // Colour model

    /// <summary>
    /// A colour as hue, saturation and value, each 0 to 1 (a hue of 1 is red again).
    /// </summary>
    struct hsv_colour {
        f32 h = 0.0f;
        f32 s = 0.0f;
        f32 v = 0.0f;

        [[nodiscard]] bool operator==(const hsv_colour &) const = default;
    };

    /// <summary>
    /// The hue, saturation and value of red, green and blue (each held to 0 to 1; one that is no number counts as 0).
    /// A grey has hue and saturation 0, black saturation 0. Pure.
    /// </summary>
    [[nodiscard]] CONJURE_API hsv_colour to_hsv(f32 r, f32 g, f32 b) noexcept;

    /// <summary>
    /// The red, green and blue (0 to 1) of a hue, saturation and value (each held to 0 to 1; a hue of 1 is red). Pure.
    /// </summary>
    [[nodiscard]] CONJURE_API math::vec3 to_rgb(const hsv_colour &hsv) noexcept;

    /// <summary>
    /// The fixed greys of the checkerboard drawn under a translucent colour (the alpha strip, a chip, a gradient's
    /// bar): conventions, the same in every theme, as the axis colours are (3.16.2, 3.16.12).
    /// </summary>
    inline constexpr theme_colour CHECKER_LIGHT = {0xcc, 0xcc, 0xcc, 0xff};
    inline constexpr theme_colour CHECKER_DARK = {0x99, 0x99, 0x99, 0xff};

    /// <summary>
    /// The side of a checkerboard square, in pixels at 100 %.
    /// </summary>
    inline constexpr f32 CHECKER_SIZE = 4.0f;

    /// <summary>
    /// Paints the checkerboard under a translucent colour in 'area' (snapped, clipped to it), for widgets a module
    /// draws itself that show a colour's alpha as the kit's do. A colour filled rounded ('radius' on 'corners') has its
    /// checkerboard rounded the same, so no grey shows past its corners.
    /// </summary>
    CONJURE_API void paint_checkerboard(
      const painter &paint,
      const rect &area,
      f32 radius = 0.0f,
      corner_flags corners = corner_flags::ALL
    );

    /*-----------------------------------------------------------------------*/
    // Colour picker

    /// <summary>
    /// The saturation and value area's height in pixels at 100 % (it is as wide as the picker).
    /// </summary>
    inline constexpr f32 PICKER_AREA_HEIGHT = 150.0f;

    /// <summary>
    /// The hue and alpha strips' height in pixels at 100 %.
    /// </summary>
    inline constexpr f32 PICKER_STRIP_HEIGHT = 12.0f;

    /// <summary>
    /// The width of each of the before and now chips in pixels at 100 % (CONTROL_TINY tall).
    /// </summary>
    inline constexpr f32 PICKER_CHIP_WIDTH = 28.0f;

    /// <summary>
    /// The diameter of the area's handle and the width of a strip's in pixels at 100 %.
    /// </summary>
    inline constexpr f32 PICKER_HANDLE = 12.0f;

    /// <summary>
    /// What a colour picker edits and shows.
    /// </summary>
    struct colour_picker_props {
        bool alpha = true;                      // the alpha strip and channel (false: the alpha stays as it is)
        bool hdr = false;                       // float channels: they may lie past 1 and below 0 (an HDR colour),
                                                // edited unclamped; 8-bit colours ignore it
        std::optional<std::array<f32, 4>> before = std::nullopt;    // the colour before the edit (the popup's opening),
                                                                    // red, green, blue, alpha in the value's own units
                                                                    // (0 to 255 for an 8-bit colour): its chip, which a
                                                                    // press puts back; nullopt: no chips of the two
    };

    /// <summary>
    /// Where a colour picker's parts land, from its top: the area, the hue strip, the alpha strip (empty without
    /// alpha), a row of the before and now chips (the before chip empty without a before) and the hex field, or for an
    /// HDR colour, which no hex spells, its intensity in that place (the chips show the colour at its hue, so the
    /// intensity is what tells a brighter one apart), then the channels; GAP_ROW apart, as wide as four channels
    /// (COLOUR_CHANNEL_WIDTH, GAP_VECTOR apart, which abut: 252 px at 100 %). 'size' is the whole picker's.
    /// </summary>
    struct colour_picker_parts {
        rect area = {};
        rect hue = {};
        rect alpha = {};
        rect before = {};
        rect now = {};
        rect hex = {};
        rect intensity = {};
        rect channels = {};
        math::vec2 size = math::vec2(0.0f, 0.0f);

        [[nodiscard]] bool operator==(const colour_picker_parts &) const = default;
    };

    /// <summary>
    /// Places a colour picker's parts from 'origin' (colour_picker_parts): with the alpha strip and the before chip
    /// each only when asked for, and the hex field when asked for, the intensity otherwise. Pure.
    /// </summary>
    [[nodiscard]] CONJURE_API colour_picker_parts arrange_colour_picker(
      const math::vec2 &origin,
      bool alpha,
      bool before,
      bool hex,
      const token_set &tokens
    ) noexcept;

    /// <summary>
    /// The text an HDR picker shows of its colour's intensity (its largest channel past 1, 1 otherwise): "Intensity
    /// 2.4", or, while it reads differently from the intensity before the edit, both with an arrow (U+2192) between
    /// them ("Intensity 1", the arrow, "2.4"), each to at most two decimals with the trailing zeros left out, written
    /// into 'buffer' in whole parts: the parts from the first that does not fit on are left out (the arrow goes with
    /// the number after it). Pure.
    /// </summary>
    [[nodiscard]] CONJURE_API std::string_view intensity_text(
      f32 now,
      std::optional<f32> before,
      std::span<char> buffer
    ) noexcept;

    /// <summary>
    /// The intensity an HDR colour's channels show (red, green and blue, 'channels' holding 3 or 4): the largest
    /// finite one past 1, else 1. Pure.
    /// </summary>
    [[nodiscard]] CONJURE_API f32 hdr_intensity(std::span<const f32> channels) noexcept;

    /// <summary>
    /// A colour picker's size for its props over an 8-bit colour (hex) or float channels (hex unless HDR). Pure.
    /// </summary>
    [[nodiscard]] CONJURE_API math::vec2 measure(
      const colour_picker_props &props,
      bool floats,
      const token_set &tokens
    ) noexcept;

    /// <summary>
    /// A colour picker (widget_kind::COLOUR_PICKER, its frame passive) over an 8-bit colour at the layout cursor (or
    /// in 'bounds', of which it takes its size from the top left): the area and the strips (COLOUR_SLIDER widgets keyed
    /// "area", "hue" and "alpha" under the picker's key, not focusable: the fields take the keyboard), the chips
    /// ("before", a button, and "now", passive), the hex field ("hex", MONO: "#rrggbb", "#rrggbbaa" while translucent;
    /// a commit that parses writes it, without alpha its alpha kept; text that is no colour is cancelled) and the
    /// channels ("channels", a vector field with channel tags, whole numbers 0 to 255, written live while dragged). The
    /// parts' results joined; any change writes 'value' at once.
    /// </summary>
    [[nodiscard]] CONJURE_API edit_result colour_picker(
      std::string_view key,
      theme_colour &value,
      const colour_picker_props &props = {},
      const std::optional<rect> &bounds = std::nullopt
    );

    /// <summary>
    /// A colour picker over 3 (RGB) or 4 (RGBA) float channels, as the 8-bit one (its hex the colour as 8-bit sRGB,
    /// none for an HDR colour; its channels COLOUR_CHANNEL_SPEED per pixel, unclamped with props.hdr, else 0 to 1).
    /// Three channels have no alpha. Asserts on another channel count; in a build without asserts it draws nothing.
    /// </summary>
    [[nodiscard]] CONJURE_API edit_result colour_picker(
      std::string_view key,
      std::span<f32> channels,
      const colour_picker_props &props = {},
      const std::optional<rect> &bounds = std::nullopt
    );

    /*-----------------------------------------------------------------------*/
    // Gradient stops

    /// <summary>
    /// The height of a stop's handle under the gradient's bar, and its width, in pixels at 100 %.
    /// </summary>
    inline constexpr f32 GRADIENT_HANDLE_HEIGHT = 10.0f;
    inline constexpr f32 GRADIENT_HANDLE_WIDTH = 10.0f;

    /// <summary>
    /// How far one Left or Right moves a handle that has the keyboard, as a share of the bar (Shift: ten times).
    /// </summary>
    inline constexpr f32 GRADIENT_NUDGE = 0.01f;

    /// <summary>
    /// A gradient stop editor's limits and look.
    /// </summary>
    struct gradient_stops_props {
        usize minStops = MIN_GRADIENT_STOPS;    // the remove button is disabled at it
        usize maxStops = MAX_LINEAR_STOPS;      // a press on the bar adds nothing at it (MAX_RADIAL_STOPS for radial)
        bool alpha = true;                      // the stops' colours may be translucent (their picker edits alpha)
        f32 width = 0.0f;                       // at the cursor: 0 takes the width left on the line
        field_mark_flags marks = field_mark_flags::NONE;    // INVALID: the bar's edge in error, and the selected
                                                            // stop's swatch and position take the marks
    };

    /// <summary>
    /// Where a gradient stop editor's parts land in 'bounds', from its top: the bar (CONTROL_TINY tall, across), the
    /// handles' row under it (a line's width of gap, GRADIENT_HANDLE_HEIGHT), then, GAP_ROW below, the selected stop's
    /// row: its colour swatch (the rest), its position field (COLOUR_CHANNEL_WIDTH) and its remove button
    /// (HEADER_ACTION square), GAP_ROW apart. 'size' is the editor's height by the bounds' width.
    /// </summary>
    struct gradient_stops_parts {
        rect bar = {};
        rect handles = {};
        rect colour = {};
        rect position = {};
        rect remove = {};
        math::vec2 size = math::vec2(0.0f, 0.0f);

        [[nodiscard]] bool operator==(const gradient_stops_parts &) const = default;
    };

    /// <summary>
    /// Places a gradient stop editor's parts in 'bounds' (gradient_stops_parts). Pure.
    /// </summary>
    [[nodiscard]] CONJURE_API gradient_stops_parts arrange_gradient_stops(
      const rect &bounds,
      const token_set &tokens
    ) noexcept;

    /// <summary>
    /// The rectangle of the handle of a stop at 'position' (0 to 1) in a handles' row under 'bar': centred on the
    /// stop's place along the bar, as wide as GRADIENT_HANDLE_WIDTH. Pure.
    /// </summary>
    [[nodiscard]] CONJURE_API rect gradient_handle(
      const rect &bar,
      const rect &handles,
      f32 position,
      const token_set &tokens
    ) noexcept;

    /// <summary>
    /// The colour of a gradient at 'position' (0 to 1): its stops' colours mixed in sRGB between the two around it, as
    /// the theme's fills draw it (the end colours hold before the first and after the last stop); a transparent black
    /// without stops. 'stops' must be ascending, as a valid theme's are. Pure.
    /// </summary>
    [[nodiscard]] CONJURE_API theme_colour gradient_colour(
      std::span<const theme_gradient_stop> stops,
      f32 position
    ) noexcept;

    /// <summary>
    /// The size of a gradient stop editor of 'width' (0 when it fills). Pure.
    /// </summary>
    [[nodiscard]] CONJURE_API math::vec2 measure(
      const gradient_stops_props &props,
      const text_metrics &metrics,
      const token_set &tokens
    );

    /// <summary>
    /// A gradient stop editor (widget_kind::GRADIENT, its frame passive) over 'stops' (ascending positions, as a valid
    /// theme's): the bar (a COLOUR_SLIDER keyed "bar"), a handle per stop (GRADIENT_STOP widgets keyed by the stop's
    /// index under the editor's key, focusable), the selected stop's swatch ("colour", which opens the picker), its
    /// position ("position", a number field 0 to 1, two decimals, held between its neighbours) and its remove button
    /// ("remove", disabled at props.minStops). The selected stop is kept per editor in the window's state. A handle
    /// pressed (or activated from the keyboard) selects its stop and moves nothing; dragged by the mouse past ImGui's
    /// drag threshold, its stop moves between its neighbours by as far as the pointer went (one edit, as a number
    /// field's drag: Escape puts it back). Stops at one place share one handle: a drag right moves the last of them,
    /// a drag left the first. The selected handle is drawn over its neighbours. While a handle has the keyboard, Left
    /// and Right nudge it GRADIENT_NUDGE (Shift ten times), Delete removes its stop, and Insert adds a stop halfway to
    /// its next neighbour (the last stop: its previous one) in the gradient's colour there, selected, the keyboard
    /// moving to its handle in the next frame (below props.maxStops). A press on the bar off the handles adds a stop
    /// there in the gradient's colour at that place and selects it (below props.maxStops). An add, a remove and a
    /// nudge are each one edit, started and committed in the frame they happen; the parts' results are joined.
    /// props.marks INVALID (a problem of the stops: a theme rule) draws the bar's edge in the error colour.
    /// </summary>
    [[nodiscard]] CONJURE_API edit_result gradient_stops(
      std::string_view key,
      std::vector<theme_gradient_stop> &stops,
      const gradient_stops_props &props = {},
      const std::optional<rect> &bounds = std::nullopt
    );
}
