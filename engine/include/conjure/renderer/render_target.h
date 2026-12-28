#pragma once

#include "conjure/renderer/gpu_ids.h"

#include "conjure/rhi/texture_format.h"

#include "conjure/core/api.h"
#include "conjure/core/math.h"
#include "conjure/core/types.h"

#include <memory>
#include <vector>

// Off-screen targets (docs/design/02_renderer.md 4.2, R12): the editor viewport and the AI agent's
// screenshots render into one and read it back synchronously through renderer::read_back. Created,
// resized and destroyed through the renderer; this class exposes only what the editor needs.
//
// A target created with depth keeps the scene depth of the frame (code sweep F384): the first view of a
// frame that renders into the target uses the target's depth texture as its depth buffer instead of a
// transient one and clears all of it, so renderer::read_back_depth reads what that view drew and 0, which is
// where nothing was drawn, everywhere else. Such a view whose viewport is smaller than the target renders with a depth
// buffer of its own size instead, and the target's depth reads 0 everywhere. Further views of the same frame
// into the same target (split screen, an overlay viewport) render with a transient depth buffer of their own and
// leave the target's depth as the first view wrote it; a frame without a view into the target leaves it as the
// last such frame did.

namespace conjure::renderer {

    struct renderer_access;

    struct render_target_desc {
        math::uvec2 size = math::uvec2(0, 0);
        // What the colour texture holds (code sweep F400): RGBA8_SRGB (the default) and BGRA8_SRGB store linear
        // values the hardware encodes, the float formats linear values, and RGBA8_UNORM display-referred
        // (sRGB-encoded) values, which is what read_back returns and ImGui shows as they are. A target drawn
        // as a sprite or sampled as colour anywhere else must not be RGBA8_UNORM: the sample would be taken as
        // linear and encoded a second time (washed out). Use the default or a float format there.
        rhi::texture_format colourFormat = rhi::texture_format::RGBA8_SRGB;
        bool withDepth = true;                  // keep the scene depth (32-bit float, reverse-Z) in the target

        [[nodiscard]] bool operator==(const render_target_desc &other) const noexcept = default;
    };

    /// <summary>
    /// A render target's depth as renderer::read_back_depth returns it: size.x * size.y reverse-Z values
    /// row by row from the top-left pixel, 1 at the near plane and 0 where nothing was drawn and in a target
    /// no view has rendered into yet. A perspective view has no far plane: its depth is the near plane's
    /// distance divided by the view depth. An orthographic one falls evenly to 0 at the far plane.
    /// </summary>
    struct depth_read_back {
        math::uvec2 size = math::uvec2(0, 0);
        std::vector<f32> depth = {};
    };

    class CONJURE_API render_target {
        public:
            /// <summary>
            /// The private state (engine/src/renderer/render_target_impl.h), reachable through renderer_access.
            /// </summary>
            struct impl;

        private:
            std::unique_ptr<impl> mImpl{};

            friend struct renderer_access;

        public:
            render_target();
            ~render_target();

            render_target(const render_target &) = delete;
            render_target &operator=(const render_target &) = delete;

        public:
            /// <summary>
            /// The description as created or last resized.
            /// </summary>
            [[nodiscard]] const render_target_desc &desc() const noexcept;

            /// <summary>
            /// Current size in pixels.
            /// </summary>
            [[nodiscard]] math::uvec2 size() const noexcept;

            /// <summary>
            /// The colour texture registered with the renderer's texture table, so the editor can bind
            /// it through imgui_renderer::register_texture. The id stays the same across
            /// renderer::resize_render_target and then resolves to the new texture, so a registered ImGui
            /// handle or a sprite holding it keeps showing the target. ImGui shows every colour format right;
            /// a sprite shows an RGBA8_SRGB, BGRA8_SRGB or float target right but an RGBA8_UNORM one too
            /// light, because that target holds display values a sprite samples as linear
            /// (render_target_desc::colourFormat).
            /// </summary>
            [[nodiscard]] gpu_texture_id colour_texture() const noexcept;

            /// <summary>
            /// True when the target was created with render_target_desc::withDepth and so keeps the scene
            /// depth of the first view of each frame that renders into it (renderer::read_back_depth), the far
            /// plane when that view's viewport is smaller than the target.
            /// </summary>
            [[nodiscard]] bool has_depth() const noexcept;

            /// <summary>
            /// Number of frames rendered into this target since creation or the last resize.
            /// </summary>
            [[nodiscard]] u64 frames_rendered() const noexcept;
    };

    /// <summary>
    /// True for the colour formats a render target may use: RGBA8_UNORM, RGBA8_SRGB, BGRA8_SRGB,
    /// RGBA16_FLOAT and R11G11B10_FLOAT. RGBA8_UNORM holds display-referred values: right for read_back and
    /// ImGui, wrong as a sprite's texture (render_target_desc::colourFormat).
    /// </summary>
    [[nodiscard]] CONJURE_API bool is_render_target_colour_format(rhi::texture_format format) noexcept;
}
