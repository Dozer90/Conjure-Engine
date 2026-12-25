#pragma once

#include "conjure/core/api.h"
#include "conjure/core/json/document.h"
#include "conjure/core/json/value.h"
#include "conjure/core/math.h"
#include "conjure/core/types.h"

#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// Editor themes (docs/design/04_editor.md D18, 3.15): a theme is data, a JSON document of semantic colour roles,
// chrome fills, fonts and metrics. This header is the data model and its rules, with no ImGui: parse a theme file,
// write one, check the 3.15 rules and reach the built-in themes. The theme library (theme_library.h) lists the
// built-in and user themes and owns the active one; the UI layer maps a theme onto ImGui.
//
// Colours are display-referred sRGB with straight alpha, written "#rrggbb" or "#rrggbbaa" (hex digits in either
// case) and read component by component, never as a packed integer. A role a validation rule reads must be opaque:
// contrast and colour difference are defined between opaque colours, and a translucent colour's would depend on
// what lies beneath it. The grid colours and the roles no rule reads may be translucent.
//
// The file (<name>.conjure-theme.json, UTF-8):
//
//   {"schema_version": 1, "name": "Deep Ocean", "base": "dark",
//    "colours": {"panel": "#0b1a24", ...},
//    "chrome": {"title": <fill>, "toolbar": <fill>, "status": <fill with "text">, "viewportBackdrop": <fill>,
//               "grid": "#78dcff10", "gridMajor": "#78dcff21"},
//    "fonts": {"ui": "Inter", "mono": "Fira Code", "size": 13},
//    "metrics": {"rounding": 5, "density": "comfortable"}}
//
// A <fill> is a colour string, {"flat": colour}, {"linear": {"angle": degrees, "stops": [[colour, position], ...]}}
// or {"radial": {"centre": [x, y], "stops": [...]}}. The status fill's object may add "text" (or hold only "text",
// which changes the text alone); a colour string for it keeps the base's status text. serialise_theme always writes
// the status fill as an object with its text, and a built-in file, which lists every member, must too. Every
// member except "name" may be left out: it takes the value of the base theme ("dark" is Midnight; the name of a
// built-in theme names that theme), except the optional colour roles of the widget kit (prefabSoft, prefabLine,
// overlay, statusDim, frame, selectionOutline). For older files, derive_theme_roles supplies these from the theme's
// own colours and serialise_theme writes the derived values. Members this version does not know are refused, so a
// misspelt role is reported instead of silently falling back.

namespace conjure::editor {

    /*-----------------------------------------------------------------------*/
    // Constants

    /// <summary>
    /// The schema_version this editor writes and reads.
    /// </summary>
    inline constexpr u32 THEME_SCHEMA_VERSION = 1;

    /// <summary>
    /// The extension of a theme file: "<name>.conjure-theme.json".
    /// </summary>
    inline constexpr std::string_view THEME_FILE_EXTENSION = ".conjure-theme.json";

    /// <summary>
    /// The base every theme falls back to unless it names a built-in theme: Midnight's values.
    /// </summary>
    inline constexpr std::string_view DARK_THEME_BASE = "dark";

    /// <summary>
    /// The fonts the built-in themes name and the editor ships next to its executable (3.15): the UI font and the
    /// font of numbers, logs, paths and code. JetBrains Mono ships too, as a family a theme may choose.
    /// </summary>
    inline constexpr std::string_view DEFAULT_UI_FONT = "Inter";
    inline constexpr std::string_view DEFAULT_MONO_FONT = "Fira Code";

    /// <summary>
    /// The longest theme name, in bytes of UTF-8.
    /// </summary>
    inline constexpr usize MAX_THEME_NAME_LENGTH = 64;

    /// <summary>
    /// How many stops a gradient takes (3.15): linear 2 to 4, radial 2 to 3.
    /// </summary>
    inline constexpr usize MIN_GRADIENT_STOPS = 2;
    inline constexpr usize MAX_LINEAR_STOPS = 4;
    inline constexpr usize MAX_RADIAL_STOPS = 3;

    /// <summary>
    /// The WCAG contrast ratios the rules ask for: body text (text, strong, muted, accentText, playText and the
    /// status text) and the faint text of hints.
    /// </summary>
    inline constexpr f64 MIN_TEXT_CONTRAST = 4.5;
    inline constexpr f64 MIN_FAINT_CONTRAST = 3.0;

    /// <summary>
    /// How far accent, play and persist must lie apart: CIEDE2000 and CIELAB lightness (L*).
    /// </summary>
    inline constexpr f64 MIN_STATE_COLOUR_DIFFERENCE = 20.0;
    inline constexpr f64 MIN_STATE_LIGHTNESS_DIFFERENCE = 8.0;

    /// <summary>
    /// The ranges of fonts.size (pixels at 100 % UI scale) and metrics.rounding (pixels).
    /// </summary>
    inline constexpr f32 MIN_FONT_SIZE = 8.0f;
    inline constexpr f32 MAX_FONT_SIZE = 32.0f;
    inline constexpr f32 MAX_ROUNDING = 12.0f;

    /*-----------------------------------------------------------------------*/
    // Colours

    /// <summary>
    /// One display-referred sRGB colour with straight alpha, 8 bits per component.
    /// </summary>
    struct theme_colour {
        u8 r = 0;
        u8 g = 0;
        u8 b = 0;
        u8 a = 255;

        [[nodiscard]] bool operator==(const theme_colour &) const = default;

        [[nodiscard]] constexpr bool is_opaque() const noexcept {
            return a == 255;
        }
    };

    /// <summary>
    /// Reads "#rrggbb" (opaque) or "#rrggbbaa", hex digits in either case; nullopt for anything else (no
    /// shorthand, no whitespace, no prefix but '#').
    /// </summary>
    [[nodiscard]] CONJURE_API std::optional<theme_colour> parse_theme_colour(std::string_view text) noexcept;

    /// <summary>
    /// The lower-case spelling of a colour: "#rrggbb" when it is opaque, "#rrggbbaa" otherwise.
    /// </summary>
    [[nodiscard]] CONJURE_API std::string to_string(const theme_colour &colour);

    /// <summary>
    /// The semantic colour roles (3.15). The editor maps them onto every ImGui colour and onto its own drawing; a
    /// theme cannot restyle one widget.
    /// </summary>
    struct theme_colours {
        theme_colour panel = {};            // panel and window background
        theme_colour head = {};             // headers, title rows
        theme_colour sunken = {};           // fields, lists, the console
        theme_colour tabbar = {};
        theme_colour menu = {};
        theme_colour line = {};             // separators and borders
        theme_colour line2 = {};            // the darker line beside 'line'
        theme_colour control = {};          // buttons, frames
        theme_colour controlLine = {};
        theme_colour text = {};
        theme_colour strong = {};           // emphasised text
        theme_colour muted = {};            // secondary text
        theme_colour faint = {};            // hints, disabled text
        theme_colour accent = {};           // selection, focus, the active tool
        theme_colour accentSoft = {};       // selection background
        theme_colour accentText = {};       // text on accentSoft
        theme_colour play = {};             // play mode
        theme_colour playSoft = {};
        theme_colour playText = {};         // text on playSoft
        theme_colour persist = {};          // pinned values (D16)
        theme_colour persistSoft = {};
        theme_colour prefab = {};           // prefab instances
        theme_colour prefabSoft = {};       // the prefab banner's fill (optional, derive_theme_roles)
        theme_colour prefabLine = {};       // the prefab banner's border (optional)
        theme_colour script = {};           // script components
        theme_colour warning = {};
        theme_colour error = {};
        theme_colour overlay = {};          // viewport chips and the view-axes disc, may be translucent (optional)
        theme_colour statusDim = {};        // secondary status-bar text (optional)
        theme_colour frame = {};            // the camera frame in the Scene view (optional)
        theme_colour selectionOutline = {}; // selected silhouettes in the Scene view (optional)

        [[nodiscard]] bool operator==(const theme_colours &) const = default;
    };

    /// <summary>
    /// A colour role has a name in the file and a member of theme_colours. An omitted optional role takes a value
    /// derived from the theme's own colours.
    /// </summary>
    struct theme_colour_role {
        std::string_view name = {};
        theme_colour theme_colours::*member = nullptr;
        bool optional = false;
    };

    /// <summary>
    /// Every colour role in the order of theme_colours (and of a written file).
    /// </summary>
    [[nodiscard]] CONJURE_API std::span<const theme_colour_role> theme_colour_roles() noexcept;

    /// <summary>
    /// 'from' moved towards 'to' by 'amount' (clamped to 0 to 1; not finite counts as 0), each component interpolated
    /// in sRGB and rounded, alpha included.
    /// </summary>
    [[nodiscard]] CONJURE_API theme_colour mix_theme_colours(
      const theme_colour &from,
      const theme_colour &to,
      f32 amount
    ) noexcept;

    /// <summary>
    /// How many steps readable_mix tries between the amount asked for and none.
    /// </summary>
    inline constexpr u32 READABLE_MIX_STEPS = 20;

    /// <summary>
    /// 'from' moved towards 'to' by 'amount' when 'text' keeps 'minimumContrast' (MIN_TEXT_CONTRAST unless given) on
    /// the result; otherwise by the largest of the amounts amount * k / READABLE_MIX_STEPS (k from
    /// READABLE_MIX_STEPS - 1 down to 0) at which it does, and when none does, by the one of them that gives 'text' the
    /// most contrast. Alpha is not read. With 'text' equal to 'to' it dims a colour towards a background as far as it
    /// stays readable on it at 'minimumContrast'. (The kit's disabled text is derived differently, holding faint's
    /// contrast class on several surfaces at once: kit::make_token_set, DISABLED_TEXT_MIX.)
    /// </summary>
    [[nodiscard]] CONJURE_API theme_colour readable_mix(
      const theme_colour &from,
      const theme_colour &to,
      f32 amount,
      const theme_colour &text,
      f64 minimumContrast = MIN_TEXT_CONTRAST
    ) noexcept;

    /// <summary>
    /// The WCAG 2 contrast ratio of two colours, 1 (equal luminance) to 21 (black on white); alpha is not read.
    /// </summary>
    [[nodiscard]] CONJURE_API f64 theme_contrast_ratio(const theme_colour &first, const theme_colour &second) noexcept;

    /// <summary>
    /// The CIEDE2000 difference of two colours (CIELAB relative to the D65 white, kL = kC = kH = 1), the measure of the
    /// DISTINCTION rule: 0 for equal colours, symmetric, about 1 where a difference starts to be seen side by side
    /// and 2 where it is seen at a glance. Alpha is not read.
    /// </summary>
    [[nodiscard]] CONJURE_API f64 theme_colour_difference(
      const theme_colour &first,
      const theme_colour &second
    ) noexcept;

    /*-----------------------------------------------------------------------*/
    // Chrome, fonts, metrics

    /// <summary>
    /// How a chrome area is filled.
    /// </summary>
    enum class theme_fill_kind : u8 {
        FLAT = 0,       // one colour
        LINEAR,         // a linear gradient, 2 to 4 stops
        RADIAL          // a radial gradient, 2 to 3 stops
    };

    /// <summary>
    /// One stop of a gradient: a colour at a position from 0 (start) to 1 (end).
    /// </summary>
    struct theme_gradient_stop {
        theme_colour colour = {};
        f32 position = 0.0f;

        [[nodiscard]] bool operator==(const theme_gradient_stop &) const = default;
    };

    /// <summary>
    /// The fill of a chrome area: a flat colour or a gradient. Gradients interpolate in sRGB between the stops, as
    /// CSS does; before the first stop the first colour holds, after the last stop the last.
    /// </summary>
    struct theme_fill {
        theme_fill_kind kind = theme_fill_kind::FLAT;
        theme_colour colour = {};                           // FLAT
        std::vector<theme_gradient_stop> stops = {};        // LINEAR, RADIAL; positions ascending
        f32 angle = 180.0f;                                 // LINEAR: CSS degrees, 90 to the right, 180 downwards
        math::vec2 centre = math::vec2(0.5f, 0.5f);         // RADIAL: fractions of the area, (0, 0) top left

        [[nodiscard]] bool operator==(const theme_fill &) const = default;
    };

    /// <summary>
    /// The chrome: the areas gradients may fill (3.15: title area, toolbar, status bar, viewport backdrop) and the
    /// 2D grid of the scene view.
    /// </summary>
    struct theme_chrome {
        theme_fill title = {};
        theme_fill toolbar = {};
        theme_fill status = {};
        theme_colour statusText = {};       // "chrome.status.text"
        theme_fill viewportBackdrop = {};   // only where the scene draws nothing
        theme_colour grid = {};
        theme_colour gridMajor = {};

        [[nodiscard]] bool operator==(const theme_chrome &) const = default;
    };

    /// <summary>
    /// Font families by name (the UI resolves them with resolve_theme_fonts) and the UI font size.
    /// </summary>
    struct theme_fonts {
        std::string ui = std::string(DEFAULT_UI_FONT);
        std::string mono = std::string(DEFAULT_MONO_FONT);
        f32 size = 13.0f;                   // pixels at 100 % UI scale, MIN_FONT_SIZE to MAX_FONT_SIZE

        [[nodiscard]] bool operator==(const theme_fonts &) const = default;
    };

    /// <summary>
    /// How much room the widgets get (metrics.density: "compact", "comfortable", "spacious").
    /// </summary>
    enum class theme_density : u8 {
        COMPACT = 0,
        COMFORTABLE,
        SPACIOUS
    };

    /// <summary>
    /// The file spelling of a density ("comfortable").
    /// </summary>
    [[nodiscard]] CONJURE_API std::string_view to_string(theme_density density) noexcept;

    /// <summary>
    /// Parses a density spelling (exact, lower case); nullopt for anything else.
    /// </summary>
    [[nodiscard]] CONJURE_API std::optional<theme_density> parse_theme_density(std::string_view text) noexcept;

    /// <summary>
    /// The shape of the widgets: corner rounding and spacing.
    /// </summary>
    struct theme_metrics {
        f32 rounding = 5.0f;                // corner radius in pixels, 0 to MAX_ROUNDING
        theme_density density = theme_density::COMFORTABLE;

        [[nodiscard]] bool operator==(const theme_metrics &) const = default;
    };

    /// <summary>
    /// A complete theme: after parse_theme every role holds a value, from the file or from the base.
    /// </summary>
    struct theme {
        std::string name = {};
        std::string base = std::string(DARK_THEME_BASE);   // what missing members fell back to
        theme_colours colours = {};
        theme_chrome chrome = {};
        theme_fonts fonts = {};
        theme_metrics metrics = {};

        [[nodiscard]] bool operator==(const theme &) const = default;
    };

    /*-----------------------------------------------------------------------*/
    // The optional roles (04b 3.16.2)

    /// <summary>
    /// The optional roles follow the theme's palette when a file leaves them out. prefabSoft is panel mixed this
    /// far towards prefab, prefabLine further, overlay is sunken at this opacity and statusDim the status text
    /// mixed this far towards the mean of the status fill's colours. frame is muted and selectionOutline is warning.
    /// </summary>
    inline constexpr f32 PREFAB_SOFT_MIX = 0.10f;
    inline constexpr f32 PREFAB_LINE_MIX = 0.30f;
    inline constexpr f32 OVERLAY_OPACITY = 0.85f;
    inline constexpr f32 STATUS_DIM_MIX = 0.16f;

    /// <summary>
    /// The values derive_theme_roles gives the optional roles.
    /// </summary>
    struct theme_derived_roles {
        theme_colour prefabSoft = {};
        theme_colour prefabLine = {};
        theme_colour overlay = {};
        theme_colour statusDim = {};
        theme_colour frame = {};
        theme_colour selectionOutline = {};

        [[nodiscard]] bool operator==(const theme_derived_roles &) const = default;
    };

    /// <summary>
    /// The optional roles derived from a theme's own colours (the mixes above). A derived value that would break
    /// its rule is pulled back towards its starting colour, as readable_mix does, until it passes: strong on
    /// prefabSoft reaches MIN_TEXT_CONTRAST, statusDim reaches MIN_FAINT_CONTRAST on every colour of the status fill.
    /// The mean of a gradient's stops is their unweighted sRGB mean.
    /// </summary>
    [[nodiscard]] CONJURE_API theme_derived_roles derive_theme_roles(const theme &value) noexcept;

    /*-----------------------------------------------------------------------*/
    // Problems

    /// <summary>
    /// The rule a problem breaks.
    /// </summary>
    enum class theme_rule : u8 {
        DOCUMENT = 0,   // not a theme document: JSON, member names and types, colour spellings, schema_version, base
        NAME,           // the name is empty, too long, not UTF-8, has control characters or surrounding spaces
        FONTS,          // an empty family, a size outside MIN_FONT_SIZE to MAX_FONT_SIZE
        METRICS,        // rounding outside 0 to MAX_ROUNDING
        GRADIENT,       // stop count, stop positions (0 to 1, ascending), a radial centre outside the area
        ALPHA,          // a role a rule reads is not opaque
        CONTRAST,       // a WCAG contrast ratio below the minimum
        DISTINCTION     // accent, play and persist too close in CIEDE2000 or in lightness
    };

    /// <summary>
    /// The name of a rule ("contrast").
    /// </summary>
    [[nodiscard]] CONJURE_API std::string_view to_string(theme_rule rule) noexcept;

    /// <summary>
    /// One thing wrong with a theme, with the path of the member it concerns ("colours.text",
    /// "chrome.status.linear.stops[2]"; "" for the document as a whole).
    /// </summary>
    struct theme_problem {
        theme_rule rule = theme_rule::DOCUMENT;
        std::string path = {};
        std::string message = {};

        [[nodiscard]] bool operator==(const theme_problem &) const = default;
    };

    /// <summary>
    /// "path: message", or the message alone for the document.
    /// </summary>
    [[nodiscard]] CONJURE_API std::string to_string(const theme_problem &problem);

    /// <summary>
    /// What parse_theme read: the complete theme (every member the document lacks or spells wrongly holds the
    /// base's value; the name is the document's own, "" when it has none) and every DOCUMENT problem found. The
    /// theme is usable only when there is none; even then it may break a rule of validate_theme.
    /// </summary>
    struct theme_parse_result {
        theme value = {};
        std::vector<theme_problem> problems = {};

        [[nodiscard]] bool ok() const noexcept {
            return problems.empty();
        }
    };

    /*-----------------------------------------------------------------------*/
    // Reading, writing, checking

    /// <summary>
    /// Reads a theme file's text (a UTF-8 byte order mark is skipped). Reports every problem, each by the path of
    /// its member, rather than stopping at the first: text that is not JSON, a root that is not an object, an
    /// unknown member, a member of the wrong type, a colour that is not "#rrggbb" / "#rrggbbaa", a fill that is not
    /// one of the forms of the header comment, a schema_version other than THEME_SCHEMA_VERSION, a missing name,
    /// an unknown base or density. Missing members take the base theme's values.
    /// </summary>
    [[nodiscard]] CONJURE_API theme_parse_result parse_theme(std::string_view text);

    /// <summary>
    /// parse_theme over a document already parsed (a protocol argument).
    /// </summary>
    [[nodiscard]] CONJURE_API theme_parse_result parse_theme(const core::json::value &root);

    /// <summary>
    /// The theme as a JSON document of the file format, every member written (a written file never depends on its
    /// base): colours in role order, numbers that are whole as integers, a number that is not finite as null (which
    /// parse_theme refuses, as validate_theme refuses the number).
    /// </summary>
    [[nodiscard]] CONJURE_API core::json::document theme_to_json(const theme &value);

    /// <summary>
    /// The text of a theme file holding this theme (pretty JSON, UTF-8, ending in a line break). A fill is written
    /// with the members of its kind only (flat: colour; linear: angle and stops; radial: centre and stops), so
    /// parse_theme(serialise_theme(t)).value == t holds for every theme parse_theme can produce: its numbers are
    /// finite, its base is "dark" or the name of a built-in, and each fill's members of the other kinds hold their
    /// defaults. Otherwise those members come back as their defaults and an unknown base as "dark".
    /// </summary>
    [[nodiscard]] CONJURE_API std::string serialise_theme(const theme &value);

    /// <summary>
    /// Checks the rules of 3.15 and returns every violation (empty: the theme may be applied): the name, fonts,
    /// metrics and gradients (2 to 4 linear stops, 2 to 3 radial, positions from 0 to 1 in ascending order, equal
    /// neighbours allowed, a radial centre inside the area); every role a contrast or difference rule reads is
    /// opaque; text, strong and muted reach MIN_TEXT_CONTRAST on panel, head and sunken, faint MIN_FAINT_CONTRAST;
    /// accentText on accentSoft, playText on playSoft, strong on prefabSoft and the status text on every colour of the
    /// status fill reach MIN_TEXT_CONTRAST, statusDim MIN_FAINT_CONTRAST on every colour of the status fill (overlay,
    /// prefabLine, frame and selectionOutline have no rule and may be translucent). Accent, play and persist differ
    /// pairwise by at least MIN_STATE_COLOUR_DIFFERENCE in CIEDE2000 and MIN_STATE_LIGHTNESS_DIFFERENCE in L*, so
    /// meaning never rests on hue alone. Contrast is the WCAG 2 ratio of relative luminances. CIELAB uses D65 white.
    /// </summary>
    [[nodiscard]] CONJURE_API std::vector<theme_problem> validate_theme(const theme &value);

    /*-----------------------------------------------------------------------*/
    // Built-in themes

    /// <summary>
    /// The built-in themes in their fixed order: Midnight (the default and the "dark" base), Autumn, Deep Ocean,
    /// Aurora, Synthwave, High contrast, then the simple dark variations of Midnight, each with its own accent:
    /// Emerald, Citrine, Amethyst, Ruby, Tangerine, Teal, Rose, Sky, Graphite (15 in all). Embedded into the editor
    /// at build time from their theme files, parsed once on the first call (thread-safe) and complete; every one
    /// passes validate_theme.
    /// </summary>
    [[nodiscard]] CONJURE_API std::span<const theme> builtin_themes();

    /// <summary>
    /// The built-in theme of that name, compared without ASCII case; nullptr when there is none.
    /// </summary>
    [[nodiscard]] CONJURE_API const theme *find_builtin_theme(std::string_view name);

    /// <summary>
    /// One built-in theme file as it was embedded.
    /// </summary>
    struct builtin_theme_file {
        std::string_view fileName = {};     // "deep-ocean.conjure-theme.json"
        std::string_view text = {};         // the file's UTF-8 text, byte for byte
    };

    /// <summary>
    /// The built-in theme files in the order of builtin_themes(), as the build embedded them from
    /// engine/src/editor/core/themes (the one copy of their values).
    /// </summary>
    [[nodiscard]] CONJURE_API std::span<const builtin_theme_file> builtin_theme_files() noexcept;

    /*-----------------------------------------------------------------------*/
    // Files and fonts

    /// <summary>
    /// The portable file name of a theme: the name in lower-case ASCII letters and digits with every other run of
    /// characters turned into one '-', cut to 48 characters, plus THEME_FILE_EXTENSION ("Deep Ocean" ->
    /// "deep-ocean.conjure-theme.json"). A name with no ASCII letter or digit gives "theme", and a stem that is a
    /// Windows device name ("con") gets "-theme" appended. Different names can give the same file name; the theme
    /// library numbers the second one.
    /// </summary>
    [[nodiscard]] CONJURE_API std::string theme_file_name(std::string_view themeName);

    /// <summary>
    /// The fonts the UI loads for a theme, given the families it can load ('available'): each family the theme
    /// names when 'available' holds it (compared without ASCII case; the result uses the spelling of 'available'),
    /// otherwise the default family (DEFAULT_UI_FONT, DEFAULT_MONO_FONT) when available holds it, otherwise the
    /// first available family, otherwise "" (the UI's own built-in font). A call that replaces any family logs one
    /// WARN naming every replacement; the size is kept.
    /// </summary>
    [[nodiscard]] CONJURE_API theme_fonts resolve_theme_fonts(
      const theme &value,
      std::span<const std::string_view> available
    );
}
