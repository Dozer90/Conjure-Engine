#include "conjure/renderer/ui_draw_list.h"

#include <algorithm>
#include <cmath>

using namespace conjure;
using namespace conjure::renderer;

void conjure::renderer::ui_draw_list::clear() noexcept {
    target = render_target_id();
    viewport = math::urect{};
    vertices.clear();
    indices.clear();
    commands.clear();
    gamePicture = false;
}

math::urect conjure::renderer::ui_command_scissor(const math::rect &clip, const math::urect &bounds) noexcept {
    if (bounds.is_empty()) {
        return math::urect{};
    }
    // Bounds past 2^24 pixels round in f32; the integer clamp below keeps the result inside them all the same.
    const u64 boundsRight = u64{bounds.x} + bounds.width;
    const u64 boundsBottom = u64{bounds.y} + bounds.height;
    const f32 left = std::max(clip.min.x, static_cast<f32>(bounds.x));
    const f32 top = std::max(clip.min.y, static_cast<f32>(bounds.y));
    const f32 right = std::min(clip.max.x, static_cast<f32>(boundsRight));
    const f32 bottom = std::min(clip.max.y, static_cast<f32>(boundsBottom));
    // Negated so that a NaN edge is refused as well: std::max and std::min hand a NaN first operand through.
    if (!(right > left) || !(bottom > top)) {
        return math::urect{};
    }
    const u64 minX = std::max(static_cast<u64>(left), u64{bounds.x});
    const u64 minY = std::max(static_cast<u64>(top), u64{bounds.y});
    const u64 maxX = std::min(static_cast<u64>(std::ceil(right)), boundsRight);
    const u64 maxY = std::min(static_cast<u64>(std::ceil(bottom)), boundsBottom);
    if (maxX <= minX || maxY <= minY) {
        return math::urect{};
    }
    return math::urect{
      static_cast<u32>(minX),
      static_cast<u32>(minY),
      static_cast<u32>(maxX - minX),
      static_cast<u32>(maxY - minY)
    };
}
