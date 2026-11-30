#pragma once

#include "conjure/editor/kit/paint.h"
#include "conjure/editor/theme.h"

#include "conjure/core/math.h"
#include "conjure/core/types.h"

// A line in colours that are data (docs/design/04b_editor_widget_kit.md 3.16.12, the Scene view's overlays): the
// theme's grid and gridMajor, which are no colour tokens, faded along the line by its distance from the camera. The
// painter draws its lines in tokens only (painter::line); this draws one with a literal colour at each end, mixed
// along it, into the painter's draw list, so the Scene view's 3D grid fades without reaching ImGui itself. Private to
// the editor's libraries. Main thread, inside an ImGui frame.

namespace conjure::editor::kit {

    /// <summary>
    /// Paints a straight line from 'from' to 'to', 'thickness' pixels wide (0: the LINE_WIDTH metric), whose colour
    /// goes from 'fromColour' at 'from' to 'toColour' at 'to' (each vertex in its end's colour, mixed along the line
    /// in sRGB with its alpha, as a gradient fill mixes). Where the draw list anti-aliases lines it is anti-aliased as
    /// ImGui's own lines are: an opaque core of the thickness less the fringe (none for a line at most a fringe wide),
    /// fading to clear over ImGui's fringe on each side, so a 1 px line covers one pixel's worth across. Without
    /// anti-aliasing it is a quad of the thickness. The draw list's clip rectangle cuts it (a kit::clip_scope). Nothing
    /// for a painter that draws nothing, a line without length or width, a coordinate or a thickness that is not
    /// finite, or two clear ends. Returns the vertices written.
    /// </summary>
    u32 paint_shaded_line(
      const painter &paint,
      const math::vec2 &from,
      const math::vec2 &to,
      const theme_colour &fromColour,
      const theme_colour &toColour,
      f32 thickness = 0.0f
    );
}
