#pragma once

#include "conjure/editor/kit/layout.h"
#include "conjure/editor/kit/tokens.h"

#include "conjure/core/api.h"
#include "conjure/core/math.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"

#include <array>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// The kit's icons (docs/design/04b_editor_widget_kit.md 3.16.6): vector icons in a strict SVG subset, parsed once,
// flattened once per pixel size into a mesh and copied into a draw list with an offset and a colour.
//
// The subset:
// - the root is <svg viewBox="x y w h"> (xmlns, width and height are accepted and ignored);
// - elements: path (every command; arcs become cubics), rect (x, y, width, height, rx, ry), circle, ellipse, line,
//   polyline, polygon, and g, whose transform may only translate and scale;
// - presentation attributes on any element: fill, fill-rule (nonzero or evenodd), stroke, stroke-width, stroke-linecap,
//   stroke-linejoin, stroke-dasharray, fill-opacity and stroke-opacity are parsed and inherited as SVG inherits them;
//   opacity is approximated: it multiplies into the fill and stroke opacity of the element and its descendants instead
//   of compositing the group, so overlapping shapes, or a stroke over its own fill, show darker where they overlap;
// - fills: a filled shape's subpaths form one region under its fill-rule, so holes work, by either rule and either
//   winding; subpaths that cross each other or themselves are drawn as the union of the subpaths instead. The hole work
//   of one icon mesh (one icon at one pixel size, all its shapes together) is capped at 4,194,304 counted steps (a
//   step is a segment pair the crossing check tests, a containment test or an edge it walks, or a point a bridge or
//   ear test tests); past them, or with a region that cannot be cut into triangles, the icon is refused at that size
//   (a crossed box in the error token and one WARN);
// - joins as SVG draws them with its initial miter limit of 4 (a sharper miter becomes a bevel), except that a corner
//   whose bevel or round join lies within ICON_FLATTEN_TOLERANCE of the miter keeps the miter (a flattened curve);
//   stroke-miterlimit itself is not supported;
// - paints: none, currentColor (the colour the widget passes), var(--<token>) (a colour token by its theme spelling,
//   such as var(--accent)) or a literal "#rrggbb" (for conventions only, such as the axes);
// - comments and an <?xml?> declaration are skipped. Anything else (another element or attribute, text content,
//   entities, CSS, a doctype) is refused and reported by its path ("svg.g[0].path[1].stroke-miterlimit"), as the theme
//   parser reports its problems.
//
// Limits, far above any real icon, so a hostile file cannot exhaust the parser or the mesher: the ICON_MAX_* and
// ICON_VIEW_BOX_* constants below. Every point of a shape lies within the viewBox grown by its longer side on each
// side, and a shape with a stroke has no stroke wider than that side and no dash that is not finite (a shape without
// one is not bounded by the width and dashes it inherits). A file beyond a limit is refused like any other problem.
//
// Missing paints default as SVG's do (fill black, stroke none). Moving the brand logo off its PNGs is a later, separate
// item. Main thread only.

struct ImDrawList;

namespace conjure::editor::kit {

    struct icon_mesh_cache;

    /*-----------------------------------------------------------------------*/
    // Limits

    /// <summary>
    /// The deepest nesting of g elements a file may have.
    /// </summary>
    inline constexpr usize ICON_MAX_GROUP_DEPTH = 32;

    /// <summary>
    /// The most elements a file may hold (the root excluded).
    /// </summary>
    inline constexpr usize ICON_MAX_ELEMENTS = 1024;

    /// <summary>
    /// The most attributes one tag may carry.
    /// </summary>
    inline constexpr usize ICON_MAX_ATTRIBUTES = 64;

    /// <summary>
    /// The most path commands an icon may hold, over all its shapes.
    /// </summary>
    inline constexpr usize ICON_MAX_COMMANDS = 4096;

    /// <summary>
    /// The smallest width or height of a viewBox, in its units.
    /// </summary>
    inline constexpr f32 ICON_VIEW_BOX_MIN_SIZE = 1.0e-3f;

    /// <summary>
    /// The largest width or height of a viewBox, and the furthest its corner may lie from the origin, in its units.
    /// </summary>
    inline constexpr f32 ICON_VIEW_BOX_MAX_EXTENT = 1.0e6f;

    /// <summary>
    /// The largest pixel size an icon is drawn at; a larger one draws nothing.
    /// </summary>
    inline constexpr f32 ICON_MAX_PIXEL_SIZE = 1024.0f;

    /// <summary>
    /// The most points an icon's flattened outlines may have at one pixel size; beyond it the icon is refused at that
    /// size (a crossed box in the error token and one WARN).
    /// </summary>
    inline constexpr usize ICON_MAX_MESH_POINTS = 4096;

    /// <summary>
    /// The most vertices an icon's mesh may have at one pixel size, half of what 16-bit indices reach; beyond it the
    /// icon is refused at that size (a crossed box in the error token and one WARN).
    /// </summary>
    inline constexpr usize ICON_MAX_MESH_VERTICES = 32768;

    /// <summary>
    /// The most dashes one subpath is cut into; a pattern that fine cannot be seen, so the subpath is stroked solid.
    /// </summary>
    inline constexpr usize ICON_MAX_DASHES = 1024;

    /*-----------------------------------------------------------------------*/
    // The parsed form

    /// <summary>
    /// One thing wrong with an icon file: the path of the element or attribute it concerns and why.
    /// </summary>
    struct icon_problem {
        std::string path = {};
        std::string message = {};

        [[nodiscard]] bool operator==(const icon_problem &) const = default;
    };

    /// <summary>
    /// "path: message", or the message alone for the document.
    /// </summary>
    [[nodiscard]] CONJURE_API std::string to_string(const icon_problem &problem);

    /// <summary>
    /// What a fill or stroke is painted with.
    /// </summary>
    enum class icon_paint_kind : u8 {
        NONE = 0,
        CURRENT_COLOUR,         // the colour the caller draws the icon in
        TOKEN,                  // a colour token, var(--name)
        LITERAL                 // a fixed "#rrggbb"
    };

    struct icon_paint {
        icon_paint_kind kind = icon_paint_kind::NONE;
        colour_token token = colour_token::CLEAR;
        theme_colour literal = {};

        [[nodiscard]] bool operator==(const icon_paint &) const = default;
    };

    enum class icon_line_cap : u8 {
        BUTT = 0,
        ROUND,
        SQUARE
    };

    enum class icon_line_join : u8 {
        MITER = 0,
        ROUND,
        BEVEL
    };

    /// <summary>
    /// How a filled shape's subpaths decide what is inside: NONZERO (SVG's initial value) fills where the outlines
    /// wind around a point any number of times other than zero, EVENODD where they cross an odd number of times.
    /// </summary>
    enum class icon_fill_rule : u8 {
        NONZERO = 0,
        EVENODD
    };

    /// <summary>
    /// One step of a path in absolute viewBox units: MOVE and LINE use points[0]; CUBIC uses points[0] and points[1]
    /// as control points and points[2] as its end; CLOSE uses none.
    /// </summary>
    enum class icon_command_kind : u8 {
        MOVE = 0,
        LINE,
        CUBIC,
        CLOSE
    };

    struct icon_command {
        icon_command_kind kind = icon_command_kind::MOVE;
        std::array<math::vec2, 3> points = {};

        [[nodiscard]] bool operator==(const icon_command &) const = default;
    };

    /// <summary>
    /// One drawn shape with its resolved style: the fill first, then the stroke, as SVG paints them.
    /// </summary>
    struct icon_element {
        std::vector<icon_command> path = {};
        icon_paint fill = {};
        icon_fill_rule fillRule = icon_fill_rule::NONZERO;
        icon_paint stroke = {};
        f32 strokeWidth = 1.0f;
        icon_line_cap cap = icon_line_cap::BUTT;
        icon_line_join join = icon_line_join::MITER;
        std::vector<f32> dashes = {};       // an even count of lengths (an odd list is repeated, as SVG says)
        f32 fillOpacity = 1.0f;             // opacity x fill-opacity
        f32 strokeOpacity = 1.0f;           // opacity x stroke-opacity

        [[nodiscard]] bool operator==(const icon_element &) const = default;
    };

    /// <summary>
    /// A parsed icon: its viewBox and its shapes in document order.
    /// </summary>
    struct icon_definition {
        rect viewBox = {};
        std::vector<icon_element> elements = {};

        [[nodiscard]] bool operator==(const icon_definition &) const = default;
    };

    /// <summary>
    /// What parse_icon_svg read and every problem found; the icon is usable only without problems.
    /// </summary>
    struct icon_parse_result {
        icon_definition value = {};
        std::vector<icon_problem> problems = {};

        [[nodiscard]] bool ok() const noexcept {
            return problems.empty();
        }
    };

    /// <summary>
    /// Parses an icon file in the subset of the header comment, reporting every problem by path rather than stopping
    /// at the first (a malformed tag ends the scan, since nothing after it can be placed).
    /// </summary>
    [[nodiscard]] CONJURE_API icon_parse_result parse_icon_svg(std::string_view text);

    /*-----------------------------------------------------------------------*/
    // The registry

    /// <summary>
    /// The flattening tolerance in pixels: a curve is cut into chords that stay this close to it. A cubic gets at most
    /// 64 chords, which keeps the bound for any cubic whose control points lie inside the viewBox at sizes up to about
    /// 480 px; a larger or wilder curve strays further. A disc (a round cap or join) is a regular polygon whose sides
    /// stay this close to its circle, with at least 12 sides however small it is, and a radius of at least half a
    /// pixel (ImGui strokes a thinner line one pixel wide).
    /// </summary>
    inline constexpr f32 ICON_FLATTEN_TOLERANCE = 0.25f;

    /// <summary>
    /// Which colours a draw gives an icon's paints.
    /// </summary>
    enum class icon_tint : u8 {
        OWN = 0,                // currentColor takes the caller's colour; tokens and literals keep their own
        CALLER                  // every paint takes the caller's colour (a disabled widget's DISABLED_TEXT content)
    };

    /// <summary>
    /// The built-in icons' names (3.16.6), embedded at build time from engine/src/editor/kit/icons/<name>.svg.
    /// </summary>
    [[nodiscard]] CONJURE_API std::span<const std::string_view> builtin_icon_names() noexcept;

    /// <summary>
    /// The icons by name and their meshes. kit_context owns one with the built-ins registered.
    /// </summary>
    class CONJURE_API icon_registry {
        private:
            struct entry {
                std::string name = {};
                icon_definition icon = {};
            };

            std::vector<entry> mIcons = {};
            std::vector<std::string> mWarnedMissing = {};       // names a draw asked for and did not find (one WARN)
            std::unique_ptr<icon_mesh_cache> mCache{};

        public:
            icon_registry();
            ~icon_registry();

            icon_registry(const icon_registry &) = delete;
            icon_registry &operator=(const icon_registry &) = delete;
            icon_registry(icon_registry &&) = delete;
            icon_registry &operator=(icon_registry &&) = delete;

        public:
            /// <summary>
            /// Registers every built-in icon. A built-in that does not parse is a defect of the build (the kit tests
            /// parse every one): it is logged as an ERROR and left out. Returns how many were registered.
            /// </summary>
            usize register_builtins();

            /// <summary>
            /// Parses and registers an icon. Fails with INVALID_ARGUMENT for an empty name or a file with problems
            /// (the message lists them) and with ALREADY_EXISTS when the name is taken.
            /// </summary>
            [[nodiscard]] core::result<void> add(std::string_view name, std::string_view svg);

            /// <summary>
            /// Unregisters an icon and drops its meshes; false when there is none of that name.
            /// </summary>
            bool remove(std::string_view name);

            /// <summary>
            /// The parsed icon of that name; nullptr when none.
            /// </summary>
            [[nodiscard]] const icon_definition *find(std::string_view name) const noexcept;

            /// <summary>
            /// True when an icon of that name is registered.
            /// </summary>
            [[nodiscard]] bool contains(std::string_view name) const noexcept {
                return find(name) != nullptr;
            }

            /// <summary>
            /// How many icons are registered.
            /// </summary>
            [[nodiscard]] usize size() const noexcept {
                return mIcons.size();
            }

            /// <summary>
            /// Draws an icon into a draw list as a square of 'pixelSize' pixels with its top-left corner at 'position'
            /// (rounded to whole pixels): currentColor paints become 'colour', var(--name) paints the token's colour in
            /// 'tokens' and literals their own, unless 'tint' is CALLER, which gives every paint 'colour'. The mesh for
            /// that pixel size is flattened at ICON_FLATTEN_TOLERANCE on first use and cached until the draw list's
            /// atlas changes or drop_meshes(). A name with no icon draws a crossed box in the error token and logs one
            /// WARN per name; so does an icon beyond ICON_MAX_MESH_POINTS or ICON_MAX_MESH_VERTICES at that size, or
            /// whose holes take more than the capped work of the header comment or cannot be cut into triangles (one
            /// WARN each time its mesh is built). A size that is not positive or above ICON_MAX_PIXEL_SIZE draws
            /// nothing. Returns the vertices written. Inside an ImGui frame.
            /// </summary>
            u32 draw(
              ImDrawList &drawList,
              std::string_view name,
              const math::vec2 &position,
              f32 pixelSize,
              const theme_colour &colour,
              const token_set &tokens,
              icon_tint tint = icon_tint::OWN
            );

            /// <summary>
            /// Forgets every cached mesh (kit_context calls it when the scale changes).
            /// </summary>
            void drop_meshes() noexcept;

            /// <summary>
            /// How many (icon, pixel size) meshes are cached.
            /// </summary>
            [[nodiscard]] usize cached_meshes() const noexcept;

            /// <summary>
            /// How many missing names have been warned about.
            /// </summary>
            [[nodiscard]] usize missing_warnings() const noexcept {
                return mWarnedMissing.size();
            }

        private:
            [[nodiscard]] const entry *find_entry(std::string_view name) const noexcept;
    };
}
