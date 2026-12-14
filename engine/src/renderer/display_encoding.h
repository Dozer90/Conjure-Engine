#pragma once

#include "conjure/renderer/ui_draw_list.h"

#include "conjure/core/math.h"
#include "conjure/core/types.h"
#include "conjure/rhi/texture_format.h"

#include <nvrhi/nvrhi.h>

// How the renderer writes display-referred colour into a target (docs/design/04_editor.md 3.14, code sweep F374 and
// F400 option B). A target stores either linear values (the float formats), linear values the hardware encodes to sRGB
// on write (the *_SRGB formats) or display values the hardware leaves alone (RGBA8_UNORM or BGRA8_UNORM: every
// swapchain, the headless runtime's target). The last kind needs the shader to encode: the blit's ENCODE_SRGB
// permutation and imgui.hlsl's per-draw flag, set for every texture whose samples are linear (an *_SRGB format, decoded
// by the sampler, or a float format). Pure functions, so the decisions are tested without a GPU.

namespace conjure::renderer {

    /// <summary>
    /// True when a colour target of this format stores display-referred (sRGB-encoded) values that the
    /// hardware does not encode on write: RGBA8_UNORM, or BGRA8_UNORM (a Vulkan swapchain's substitute for it).
    /// A shader writing linear values into one encodes them itself. The *_SRGB formats are encoded by the
    /// hardware and the float formats hold linear values. The same formats as ui_target_is_display_referred, the
    /// targets the game UI draws into, so the blit, ImGui and ui_pass cannot disagree about a target.
    /// </summary>
    [[nodiscard]] constexpr bool shader_encodes_srgb(rhi::texture_format target) noexcept {
        return ui_target_is_display_referred(target);
    }

    /// <summary>
    /// True when sampling a texture of this format hands the shader linear values: an *_SRGB format (the
    /// sampler decodes it) or a float format (it stores linear values: a float render target, an HDR
    /// texture). The UNORM and SNORM formats hand over what they store, display values for the font atlas
    /// and an RGBA8_UNORM render target; depth formats are not colour and count as not linear.
    /// </summary>
    [[nodiscard]] bool texture_samples_linear(nvrhi::Format texture) noexcept;

    /// <summary>
    /// ImGui, per draw command: true when the texture's samples are linear (texture_samples_linear: an
    /// *_SRGB or float format) and the target stores display values (shader_encodes_srgb). The shader then
    /// encodes the texel before it meets ImGui's display-referred vertex colour. The font atlas and every
    /// UNORM texture already hold display values and pass through.
    /// </summary>
    [[nodiscard]] constexpr bool imgui_encodes_texture(rhi::texture_format target, bool linearTexture) noexcept {
        return linearTexture && shader_encodes_srgb(target);
    }

    /// <summary>
    /// The clear value that shows a display-referred colour (sRGB-encoded, 0 to 1, as a theme author writes
    /// it) on a target of this format: the colour itself where the target stores display values
    /// (shader_encodes_srgb), its linear equivalent everywhere else (the hardware encodes an *_SRGB target
    /// on write, a float target holds linear values). Alpha is never converted. Every channel is clamped to
    /// [0, 1] and a NaN channel reads 0.
    /// </summary>
    [[nodiscard]] math::vec4 display_clear_value(const math::vec4 &displayColour, rhi::texture_format target) noexcept;
}
