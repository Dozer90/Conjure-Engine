#include "ui/paint.h"

namespace conjure::ui::detail {

    void paint_box(const element &box, const math::rect &rect, draw_writer &out) {
        const u32 fill = pack_display_colour(box.colour);
        if ((fill >> 24) == 0) {
            return;
        }
        out.solid(rect, fill);
    }
}
