#pragma once

#include "conjure/core/image.h"
#include "conjure/core/math.h"
#include "conjure/core/types.h"
#include "conjure/rhi/texture_format.h"

#include <string_view>

// The Dear ImGui frame helpers of the tests that draw through the renderer's imgui_renderer: the renderer's own
// test_imgui_renderer.cpp and tests/golden's imgui_frame golden, which compiles this file in by path.
//
//   imgui_context_scope imgui(640, 360);                          // the case's own ImGui context
//   const frame_target target = make_frame_target(device, 640, 360, rhi::texture_format::RGBA8_SRGB, "name");
//   const core::image texels = draw_and_read_back(device, backend, target, drawData, opaqueBlack);
//
// imgui_renderer exists in editor builds only (docs/design/02_renderer.md 3.11), so outside them this header
// declares nothing.

#if defined(CONJURE_BUILD_EDITOR) && CONJURE_BUILD_EDITOR

#include "conjure/renderer/imgui_renderer.h"

#include "conjure/rhi/device.h"

#include <imgui.h>
#include <nvrhi/nvrhi.h>

namespace conjure::testing::imgui_frame_support {

    /// <summary>
    /// The case's own Dear ImGui context, destroyed with the scope: the default font (built at once, as the 1.91
    /// backend expects of a context it draws), StyleColorsDark, a 'width' x 'height' display and 1/60 s frames, no
    /// ini or log file, and no input (the mouse stays off the display, so nothing is hovered).
    /// </summary>
    class imgui_context_scope {
        private:
            ImGuiContext *mContext = nullptr;

        public:
            imgui_context_scope(u32 width, u32 height);
            ~imgui_context_scope();

            imgui_context_scope(const imgui_context_scope &) = delete;
            imgui_context_scope &operator=(const imgui_context_scope &) = delete;
            imgui_context_scope(imgui_context_scope &&) = delete;
            imgui_context_scope &operator=(imgui_context_scope &&) = delete;
    };

    /// <summary>
    /// The texture a frame is drawn into, its framebuffer and the command list that draws and reads it back.
    /// Declare it after the device, so it is released before the device is destroyed.
    /// </summary>
    struct frame_target {
        nvrhi::TextureHandle texture = nullptr;
        nvrhi::FramebufferHandle framebuffer = nullptr;
        nvrhi::CommandListHandle commandList = nullptr;
    };

    /// <summary>
    /// A 'width' x 'height' render target on 'device' (kept in the render-target state) with its framebuffer and a
    /// command list, or the case fails. 'format' is one of the two formats imgui_renderer draws to: RGBA8_UNORM makes
    /// an RGBA8 UNORM texture, any other value an RGBA8 sRGB one.
    /// </summary>
    [[nodiscard]] frame_target make_frame_target(
      rhi::device &device,
      u32 width,
      u32 height,
      rhi::texture_format format,
      std::string_view debugName
    );

    /// <summary>
    /// Clears the target to 'clearColour', draws 'drawData' into it with 'backend', copies it into a staging texture,
    /// waits for the GPU and returns the texels as an RGBA8 image of the target's size: the bytes the texture holds,
    /// sRGB-encoded on an sRGB target.
    /// </summary>
    [[nodiscard]] core::image draw_and_read_back(
      rhi::device &device,
      renderer::imgui_renderer &backend,
      const frame_target &target,
      ImDrawData *drawData,
      const math::vec4 &clearColour
    );
}

#endif
