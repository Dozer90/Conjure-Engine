#pragma once

#include "conjure/editor/kit/layout.h"
#include "conjure/editor/kit/record.h"
#include "conjure/editor/kit/tokens.h"

#include "conjure/core/api.h"
#include "conjure/core/enum_flags.h"
#include "conjure/core/math.h"
#include "conjure/core/types.h"

#include <span>
#include <string_view>

// Painting with tokens (docs/design/04b_editor_widget_kit.md 3.16.4): the painter every kit widget and every module
// widget draws through, and the text metrics their measure() functions take.
//
// A painter draws into one ImGui draw list with the tokens of a kit context: fills (flat, or the theme's linear and
// radial chrome fills), strokes drawn inside the rectangle, dashed outlines and lines, rings drawn outside it (the
// focus ring, the persisted mark), lines, dots and circles, icons and text in a type role. Shapes are snapped to whole
// pixels, so a 1 px edge covers exactly one pixel; a clip_scope cuts what a painter draws at a rectangle. Every text
// goes through the typography (the ligatures of the mono roles included), which hands its source text to ImGui's log
// when logging is on, and into the frame record of the widget being drawn.
//
// text_metrics is what a widget's pure measure() reads: kit_context gives the typography's, and tests inject
// fixed_text_metrics, so layout is tested without fonts or ImGui.

struct ImDrawList;

namespace conjure::editor::kit {

    class kit_context;

    /*-----------------------------------------------------------------------*/
    // Text metrics

    /// <summary>
    /// How big a text is in a type role: the interface every measure() takes.
    /// </summary>
    class CONJURE_API text_metrics {
        public:
            virtual ~text_metrics();

        public:
            /// <summary>
            /// The text's advance width and the role's line height, in pixels.
            /// </summary>
            [[nodiscard]] virtual math::vec2 measure(type_role role, std::string_view text) const = 0;
    };

    /// <summary>
    /// Deterministic metrics for tests and headless layout: every character (UTF-8 code point) advances the role's size
    /// times 'emAdvance', the line height is the role's (or its size times 1.25 when it has none, rounded to whole
    /// pixels), all times 'scale'.
    /// </summary>
    class CONJURE_API fixed_text_metrics final : public text_metrics {
        private:
            f32 mEmAdvance = 0.6f;
            f32 mScale = 1.0f;

        public:
            /// <summary>
            /// Metrics of 'emAdvance' ems per character, all times 'scale'.
            /// </summary>
            explicit fixed_text_metrics(f32 emAdvance = 0.6f, f32 scale = 1.0f) noexcept;
            ~fixed_text_metrics() override;

        public:
            /// <summary>
            /// The text's code points times the role's size times emAdvance, by the role's line height, all
            /// times scale.
            /// </summary>
            [[nodiscard]] math::vec2 measure(type_role role, std::string_view text) const override;
    };

    /// <summary>
    /// The number of UTF-8 code points in a text: every byte that is not a continuation byte (10xxxxxx) starts one.
    /// Continuation bytes join the code point before them, so a stray one counts as nothing and a lead byte without
    /// its continuations as one.
    /// </summary>
    [[nodiscard]] CONJURE_API usize count_code_points(std::string_view text) noexcept;

    /// <summary>
    /// A text measured with the current kit context's metrics; zero without a current context.
    /// </summary>
    [[nodiscard]] CONJURE_API math::vec2 measure_text(type_role role, std::string_view text);

    /// <summary>
    /// True when painter::text_in cuts a text 'textWidth' wide in a rectangle 'width' wide: the rectangle has no width,
    /// or the text is wider than it by more than the rounding of a rectangle measured for it. Pure.
    /// </summary>
    [[nodiscard]] CONJURE_API bool cuts_text(f32 textWidth, f32 width) noexcept;

    /*-----------------------------------------------------------------------*/
    // Chrome fills

    /// <summary>
    /// How many segments approximate the ellipses of a radial fill (a fan in the middle, one ring per stop).
    /// </summary>
    inline constexpr u32 RADIAL_FILL_SEGMENTS = 32;

    /// <summary>
    /// How many widening rounded rectangles a shadow is drawn with (painter::shadow), each at this share of SHADE's
    /// opacity, so it is deepest at the edge and fades over its size.
    /// </summary>
    inline constexpr i32 SHADOW_LAYERS = 4;

    /// <summary>
    /// Fills a rectangle with a theme fill in a draw list and returns the vertices written. FLAT is one rectangle.
    /// LINEAR follows CSS: the gradient line runs through the centre at fill.angle (0 upwards, 90 to the right, 180
    /// downwards) and is long enough that the two corners it meets first and last take exactly the first and the last
    /// stop; the rectangle is cut into one convex band per stretch between stops (and before the first and after the
    /// last stop, where the end colours hold), each coloured per vertex, so any angle is exact with at most six
    /// vertices a band. RADIAL is an ellipse at fill.centre (fractions of the rectangle) through the farthest corner,
    /// as CSS's farthest-corner ellipse: a fan for the middle and a ring of RADIAL_FILL_SEGMENTS segments per stop,
    /// clipped to the rectangle. A fill without stops, or with one, is drawn flat in fill.colour or that stop's colour.
    /// Nothing (0) for an empty rectangle. Gradients interpolate in sRGB, as the theme file means them.
    /// </summary>
    CONJURE_API u32 paint_theme_fill(ImDrawList &drawList, const rect &area, const theme_fill &fill);

    /*-----------------------------------------------------------------------*/
    // The painter

    /// <summary>
    /// Which corners of a rectangle are rounded (an axis tag rounds its outer side only, 3.16.12).
    /// </summary>
    enum class corner_flags : u8 {
        NONE = 0,
        TOP_LEFT = 1 << 0,
        TOP_RIGHT = 1 << 1,
        BOTTOM_LEFT = 1 << 2,
        BOTTOM_RIGHT = 1 << 3,
        LEFT = TOP_LEFT | BOTTOM_LEFT,
        RIGHT = TOP_RIGHT | BOTTOM_RIGHT,
        TOP = TOP_LEFT | TOP_RIGHT,
        BOTTOM = BOTTOM_LEFT | BOTTOM_RIGHT,
        ALL = LEFT | RIGHT
    };
    CONJURE_ENUM_FLAGS(corner_flags);

    /// <summary>
    /// Where text_in places a text along its rectangle.
    /// </summary>
    enum class text_align : u8 {
        LEFT = 0,
        CENTRE,
        RIGHT
    };

    /// <summary>
    /// Where text_in ends a text it cuts, before the ellipsis: after the last character that fits, or after the last
    /// whole word that does ("Max fixed steps..."), inside a word only where not even the first one fits.
    /// </summary>
    enum class text_cut : u8 {
        CHARACTERS = 0,
        WORDS
    };

    /// <summary>
    /// How an icon is turned about its centre: NONE as drawn, QUARTER a quarter turn that points a downward icon right
    /// (chevron.down rotated -90 degrees: a collapsed section or group, 3.16.6), HALF a half turn that points it up (an
    /// open dropdown's chevron, 3.16.12).
    /// </summary>
    enum class icon_turn : u8 {
        NONE = 0,
        QUARTER,
        HALF
    };

    /// <summary>
    /// Draws with tokens into one draw list. Cheap to make and copy: one per widget draw.
    /// </summary>
    class CONJURE_API painter final {
        private:
            ImDrawList *mDrawList = nullptr;
            kit_context *mKit = nullptr;
            u32 mRecordItem = NO_RECORD_ITEM;     // the frame record's item texts are recorded to

        public:
            /// <summary>
            /// A painter over a draw list with a kit context's tokens, typography and icons; texts are recorded to the
            /// frame record's item 'recordItem' (NO_RECORD_ITEM: none).
            /// </summary>
            painter(ImDrawList &drawList, kit_context &kit, u32 recordItem = NO_RECORD_ITEM) noexcept;

        private:
            // A painter that draws nothing: window() without a kit context or a window.
            painter() noexcept;

        public:
            /// <summary>
            /// A painter over the current ImGui window's draw list with the current kit context. Asserts that both
            /// exist; without them (a build without asserts) it is a painter that draws nothing. It reads the window
            /// without marking it written, so painting right after Begin() leaves IsItemHovered() working for the
            /// title bar or tab.
            /// </summary>
            [[nodiscard]] static painter window(u32 recordItem = NO_RECORD_ITEM);

            /// <summary>
            /// Fills a rectangle (snapped) in a token, optionally rounded at 'corners'.
            /// </summary>
            void fill(
              const rect &area,
              colour_token colour,
              f32 radius = 0.0f,
              corner_flags corners = corner_flags::ALL
            ) const;

            /// <summary>
            /// Fills a rectangle (snapped) in a literal colour: values that are data, such as a colour swatch.
            /// </summary>
            void fill_colour(
              const rect &area,
              const theme_colour &colour,
              f32 radius = 0.0f,
              corner_flags corners = corner_flags::ALL
            ) const;

            /// <summary>
            /// Fills a rectangle (snapped) with literal colours at its four corners, mixed across it (values that are
            /// data: a colour picker's saturation and value area, its hue and alpha strips, a gradient's bar). Square
            /// corners.
            /// </summary>
            void fill_gradient(
              const rect &area,
              const theme_colour &topLeft,
              const theme_colour &topRight,
              const theme_colour &bottomRight,
              const theme_colour &bottomLeft
            ) const;

            /// <summary>
            /// Fills a rectangle (snapped) with a chrome fill: flat, linear or radial (theme_fill's rules). Returns the
            /// vertices written.
            /// </summary>
            u32 fill(const rect &area, fill_token chrome) const;

            /// <summary>
            /// An outline drawn inside the rectangle (snapped): 'thickness' pixels (0: the LINE_WIDTH metric), covering
            /// exactly that many pixels inside each edge.
            /// </summary>
            void stroke(
              const rect &area,
              colour_token colour,
              f32 radius = 0.0f,
              f32 thickness = 0.0f,
              corner_flags corners = corner_flags::ALL
            ) const;

            /// <summary>
            /// A dashed outline drawn inside the rectangle (snapped): dashes of 'dash' pixels with gaps of 'gap' (each
            /// scaled by nothing: pass metric values), 'thickness' pixels (0: LINE_WIDTH). With a 'radius' the corners
            /// are solid quarter arcs and the dashes run along the straight edges between them, each edge's pattern
            /// starting after its arc; without one the corners are square. A dash is at least one pixel and neither a
            /// dash nor a gap is longer than the rectangle; only the dashes inside the draw list's clip rectangle are
            /// written.
            /// </summary>
            void dashed(
              const rect &area,
              colour_token colour,
              f32 dash,
              f32 gap,
              f32 thickness = 0.0f,
              f32 radius = 0.0f
            ) const;

            /// <summary>
            /// A ring drawn outside the rectangle (snapped): 'offset' pixels away from its edge and 'thickness' wide
            /// (0: LINE_WIDTH), covering exactly those pixels, its corners following 'radius' at 'corners' (the focus
            /// ring, the persisted field's mark; a vector component joined to its axis tag rounds its outer side only).
            /// </summary>
            void ring(
              const rect &area,
              colour_token colour,
              f32 radius = 0.0f,
              f32 thickness = 0.0f,
              f32 offset = 0.0f,
              corner_flags corners = corner_flags::ALL
            ) const;

            /// <summary>
            /// A line from 'from' to 'to', 'thickness' pixels (0: LINE_WIDTH). A horizontal or vertical line is filled
            /// as a snapped rectangle, so it is crisp.
            /// </summary>
            void line(const math::vec2 &from, const math::vec2 &to, colour_token colour, f32 thickness = 0.0f) const;

            /// <summary>
            /// A dashed line from 'from' to 'to', 'thickness' pixels (0: LINE_WIDTH): dashes of 'dash' pixels with gaps
            /// of 'gap' (pass metric values), the first dash starting at 'from' (an outline whose corners a projection
            /// turned, such as a camera's frame in the Scene view). A horizontal or vertical line is filled as snapped
            /// rectangles, as line() fills it, so it is crisp; any other is stroked dash by dash. A dash is at least
            /// one pixel and neither a dash nor a gap is longer than the line; only the dashes inside the draw list's
            /// clip rectangle are written, at most 32768. Nothing for a line without length or a coordinate that is
            /// not finite. With a 'phase' the pattern starts that many pixels before 'from' (a dash in its first
            /// 'dash' pixels, then a gap) and its dashes and gaps keep their length however short the line: an outline
            /// drawn line by line passes on the length it has drawn so far, so its dashes run on across its joins,
            /// where each short line would start with a dash and read solid.
            /// </summary>
            void dashed_line(
              const math::vec2 &from,
              const math::vec2 &to,
              colour_token colour,
              f32 dash,
              f32 gap,
              f32 thickness = 0.0f,
              f32 phase = 0.0f
            ) const;

            /// <summary>
            /// An open line through 'points' in order, 'thickness' pixels (0: LINE_WIDTH), anti-aliased, each segment
            /// drawn on its own, so a sharp turn reaches no further than its point (a sparkline's spike shows at its
            /// value; ImGui's mitred joins reach up to ten times the width past it). Nothing for fewer than two points
            /// or a point that is not finite.
            /// </summary>
            void polyline(std::span<const math::vec2> points, colour_token colour, f32 thickness = 0.0f) const;

            /// <summary>
            /// A convex shape through 'points', clockwise on the screen: filled with 'fill', then outlined with 'edge',
            /// 'thickness' pixels (0: LINE_WIDTH) centred on its sides, with sharp corners. CLEAR leaves either out.
            /// Nothing for fewer than three points, more than 16, or a point that is not finite.
            /// </summary>
            void polygon(
              std::span<const math::vec2> points,
              colour_token fill,
              colour_token edge,
              f32 thickness = 0.0f
            ) const;

            /// <summary>
            /// A convex polygon with literal colours, for Scene handles shaded from the current accent.
            /// </summary>
            void polygon(
              std::span<const math::vec2> points,
              const theme_colour &fill,
              const theme_colour &edge,
              f32 thickness = 0.0f
            ) const;

            /// <summary>
            /// A filled circle of 'diameter' whose bounding square starts at the whole pixel nearest to 'centre' less
            /// half the diameter.
            /// </summary>
            void dot(const math::vec2 &centre, f32 diameter, colour_token colour) const;

            /// <summary>
            /// dot() in a literal colour, for one that is data: a light's own colour on its handles.
            /// </summary>
            void dot(const math::vec2 &centre, f32 diameter, const theme_colour &colour) const;

            /// <summary>
            /// A circle's outline drawn inside the disc dot() fills for the same centre and diameter: 'thickness'
            /// pixels (0: LINE_WIDTH) wide, so a ring drawn over a dot edges it exactly (a hovered ball of the Scene
            /// view's view-axes disc). Nothing for a diameter at or below the thickness, or one that is not finite.
            /// </summary>
            void circle(const math::vec2 &centre, f32 diameter, colour_token colour, f32 thickness = 0.0f) const;

            /// <summary>
            /// An icon of the kit context's registry as a square of 'pixelSize' at 'position' (rounded); currentColor
            /// becomes the token's colour. Inside a disabled scope every paint becomes it, token and literal paints
            /// included, so the icon is wholly in the token the caller passes (the kit's widgets pass DISABLED_TEXT
            /// there). A missing icon draws a crossed box in the error token (one WARN per name).
            /// </summary>
            void icon(std::string_view name, const math::vec2 &position, f32 pixelSize, colour_token colour) const;

            /// <summary>
            /// An icon as icon() draws it, turned about the centre of its square.
            /// </summary>
            void icon(
              std::string_view name,
              const math::vec2 &position,
              f32 pixelSize,
              colour_token colour,
              icon_turn turn
            ) const;

            /// <summary>
            /// A texture of the ImGui renderer (an ImTextureID, such as a scene picture's render target) stretched over
            /// the rectangle (snapped), from 'uvMin' to 'uvMax' of the texture, untinted, its corners rounded by
            /// 'radius' pixels. Pictures are data: no token colours them. Nothing for texture 0 or an empty rectangle.
            /// </summary>
            void image(
              u64 texture,
              const rect &area,
              const math::vec2 &uvMin = math::vec2(0.0f, 0.0f),
              const math::vec2 &uvMax = math::vec2(1.0f, 1.0f),
              f32 radius = 0.0f
            ) const;

            /// <summary>
            /// A text in a role with its top-left corner at 'position' (rounded); it goes to ImGui's log when logging
            /// is on and to the recorded item. Returns its measured size.
            /// </summary>
            math::vec2 text(
              type_role role,
              const math::vec2 &position,
              colour_token colour,
              std::string_view text
            ) const;

            /// <summary>
            /// A text in a role inside a rectangle: centred vertically, placed along it by 'align', and cut with an
            /// ellipsis when it is more than 1/16 px wider than the rectangle (a rectangle measured for the text can
            /// come out a few ulps narrower), where 'cut' says; a rectangle without width (0 or less) shows none of it.
            /// The full text is still logged and recorded.
            /// </summary>
            void text_in(
              type_role role,
              const rect &area,
              colour_token colour,
              std::string_view text,
              text_align align = text_align::LEFT,
              text_cut cut = text_cut::CHARACTERS
            ) const;

            /// <summary>
            /// A soft shadow under a rectangle (popups, menus): SHADOW_LAYERS widening rounded rectangles of SHADE
            /// (black), 'size' pixels beyond it and half of that lower, deepest at its edge; nothing for a shade
            /// without opacity.
            /// </summary>
            void shadow(const rect &area, f32 radius, f32 size) const;

            /// <summary>
            /// The packed ImGui colour of a token (for code that must hand a colour to ImGui).
            /// </summary>
            [[nodiscard]] u32 packed(colour_token colour) const noexcept;

            /// <summary>
            /// The tokens of its kit context; empty tokens for a painter that draws nothing.
            /// </summary>
            [[nodiscard]] const token_set &tokens() const noexcept;

            /// <summary>
            /// The draw list it paints into; nullptr for a painter that draws nothing.
            /// </summary>
            [[nodiscard]] ImDrawList *draw_list() const noexcept {
                return mDrawList;
            }

            /// <summary>
            /// The kit context whose tokens it paints with; nullptr for a painter that draws nothing.
            /// </summary>
            [[nodiscard]] kit_context *kit() const noexcept {
                return mKit;
            }

        private:
            [[nodiscard]] bool usable() const noexcept {
                return mDrawList != nullptr && mKit != nullptr;
            }

            void record_text(std::string_view text, bool whole) const;
    };

    /// <summary>
    /// Narrows what a painter's draw list shows to a rectangle (snapped) for its lifetime, intersected with the clip
    /// rectangle it had: the overlays of a picture that reach past its edge (a selection outline, a camera frame) end
    /// there instead of running over the strip above it. Only drawing is clipped, never ImGui's hit testing: the
    /// widgets submitted meanwhile keep their window's clip for the hover. A painter that draws nothing pushes
    /// nothing. Cannot be copied or moved.
    /// </summary>
    class CONJURE_API clip_scope final {
        private:
            ImDrawList *mDrawList = nullptr;

        public:
            /// <summary>
            /// Pushes 'area' onto the painter's draw list.
            /// </summary>
            clip_scope(const painter &paint, const rect &area);

            /// <summary>
            /// Pops what the constructor pushed.
            /// </summary>
            ~clip_scope();

            clip_scope(const clip_scope &) = delete;
            clip_scope &operator=(const clip_scope &) = delete;
            clip_scope(clip_scope &&) = delete;
            clip_scope &operator=(clip_scope &&) = delete;
    };
}
