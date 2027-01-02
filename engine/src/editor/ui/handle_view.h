#pragma once

#include "conjure/core/math.h"
#include "conjure/core/types.h"

#include <algorithm>
#include <cmath>

// Where the editor's own handles stand and what they are seen through: the Rotate tool's rings (rotate_rings.h) and the
// Scale tool's lines and squares (scale_handles.h).

namespace conjure::editor::ui {

    struct handle_view {
        math::mat4 view = math::mat4(1.0f);
        math::mat4 projection = math::mat4(1.0f);
        math::vec3 centre = math::vec3(0.0f);       // in the world
        math::mat3 axes = math::mat3(1.0f);         // unit columns, in the world
        math::vec2 rectMin = math::vec2(0.0f);      // the picture, in pixels
        math::vec2 rectSize = math::vec2(1.0f);
    };

    /// <summary>
    /// Where a point of the view's space is drawn, in pixels.
    /// </summary>
    [[nodiscard]] inline math::vec2 pixel_of(const handle_view &view, const math::vec3 &point) noexcept {
        const math::vec4 clip = view.projection * math::vec4(point, 1.0f);
        const math::vec2 share = math::vec2(clip) / clip.w * 0.5f + 0.5f;
        return view.rectMin + math::vec2(share.x, 1.0f - share.y) * view.rectSize;
    }

    /// <summary>
    /// How deep a point of the view's space lies in the picture; 0 or less behind the eye.
    /// </summary>
    [[nodiscard]] inline f32 depth_of(const handle_view &view, const math::vec3 &point) noexcept {
        return (view.projection * math::vec4(point, 1.0f)).w;
    }

    /// <summary>
    /// The length that spans 'clipSize' of the picture's clip space at this depth, as ImGuizmo sizes its handles.
    /// </summary>
    [[nodiscard]] inline f32 handle_length(const handle_view &view, f32 depth, f32 clipSize) noexcept {
        const f32 ratio = view.rectSize.x / view.rectSize.y;
        return clipSize * depth / (std::abs(view.projection[0][0]) * std::min(1.0f, ratio));
    }
}
