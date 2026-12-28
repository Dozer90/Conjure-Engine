#pragma once

#include "conjure/editor/kit/paint.h"
#include "conjure/editor/kit/tokens.h"
#include "conjure/editor/theme.h"

#include "conjure/core/math.h"
#include "conjure/core/types.h"

#include <vector>

// Conjure's wordmark (#469): the name with the flame over its j, drawn from the vector icons brand.wordmark and
// brand.flame (docs/design/04b_editor_widget_kit.md 3.16.6), which hold the paths of
// docs/assets/brand/conjure-wordmark-on-dark.svg. The flame carries that file's radial gradient, which no icon paint
// can say: its mesh is cut into short edges and each vertex takes the gradient's colour at its place, once for the size
// it is drawn at. The letters are white, or the theme's strong text where white does not show on its panel. Private to
// the editor's libraries. Main thread, inside an ImGui frame.

namespace conjure::editor::kit {

    /// <summary>
    /// The wordmark's box in its own units, the viewBox of its drawings.
    /// </summary>
    inline constexpr math::vec2 WORDMARK_BOX = math::vec2(1024.0f, 348.0f);

    /// <summary>
    /// The longest edge of the flame's mesh in the wordmark's units: short enough that colours mixed along an edge
    /// cannot be told from the gradient's own.
    /// </summary>
    inline constexpr f32 WORDMARK_FLAME_EDGE = 16.0f;

    /// <summary>
    /// The gradient's colour of the flame at a point in the wordmark's units.
    /// </summary>
    [[nodiscard]] theme_colour flame_colour(const math::vec2 &point) noexcept;

    /// <summary>
    /// The letters' colour in a theme: white, or its strong text where that stands out more from its panel.
    /// </summary>
    [[nodiscard]] theme_colour wordmark_ink(const token_set &tokens) noexcept;

    /// <summary>
    /// A mesh of triangles: its points, each point's coverage (0 at the outside of an anti-aliased edge, 255 inside)
    /// and three indices into the points per triangle.
    /// </summary>
    struct covered_mesh {
        std::vector<math::vec2> points = {};
        std::vector<u8> coverage = {};
        std::vector<u32> triangles = {};
    };

    /// <summary>
    /// Halves every edge longer than 'longest' until none is, keeping the surface and its coverage as they are:
    /// triangles that share an edge share its middle too, so no gap opens between them. A mesh that would grow past
    /// 16384 points stops being cut where it is. Nothing for a 'longest' that is not positive.
    /// </summary>
    void split_long_edges(covered_mesh &mesh, f32 longest);

    /// <summary>
    /// The size the wordmark is drawn at when given 'width' pixels: whole pixels, no wider than ICON_MAX_PIXEL_SIZE,
    /// and in steps of 16 below its full width, so resizing a window does not build a mesh for every width it passes.
    /// Zero for a width too small to draw.
    /// </summary>
    [[nodiscard]] math::vec2 wordmark_size(f32 width) noexcept;

    /// <summary>
    /// Draws the wordmark. It keeps the flame, cut and coloured, for the size it drew last, so a frame at the same size
    /// only writes it; the letters come from the icon registry, which keeps its own meshes.
    /// </summary>
    class wordmark final {
        private:
            covered_mesh mFlame = {};           // in pixels from the corner of the icon's square
            std::vector<u32> mColours = {};     // each point's colour and coverage, as ImGui packs a vertex's
            f32 mFlameSize = 0.0f;              // the size mFlame was cut for; 0: none yet

        public:
            wordmark();
            ~wordmark();

            wordmark(const wordmark &) = delete;
            wordmark &operator=(const wordmark &) = delete;

        public:
            /// <summary>
            /// Draws it with its top-left corner at 'position', at wordmark_size('width'). Nothing for a painter that
            /// draws nothing. Returns the vertices written.
            /// </summary>
            u32 draw(const painter &paint, const math::vec2 &position, f32 width);
    };
}
