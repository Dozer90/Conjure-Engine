#include "ui/paint.h"

namespace conjure::ui::detail {

    void paint_box(const math::vec4 &colour, const math::rect &rect, f32 opacity, draw_writer &out) {
        const u32 fill = fade_colour(pack_display_colour(colour), opacity);
        if ((fill >> 24) == 0) {
            return;
        }
        out.solid(rect, fill);
    }
}
