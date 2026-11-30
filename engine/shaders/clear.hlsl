// Clear (docs/design/02_renderer.md 3.1, code sweep F374): fills the bound colour target with one colour through
// the fullscreen triangle. renderer::render clears the swapchain's back buffer with it when the back buffers
// cannot be transfer destinations (a Vulkan surface without TRANSFER_DST), where clearTextureFloat is not
// allowed. The colour arrives already in the target's encoding (display_clear_value), so it is written as it
// is, exactly what a clear would store.

#include "common.hlsli"
#include "fullscreen.hlsli"

CONJURE_PUSH_CONSTANTS cbuffer clear_constants : register(b1, space0) {
    float4 gColour;
};

fullscreen_output vs_main(uint vertexId : SV_VertexID) {
    return fullscreen_vs(vertexId);
}

float4 ps_main(fullscreen_output input) : SV_Target0 {
    return gColour;
}
