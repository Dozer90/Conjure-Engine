// Blit (docs/design/02_renderer.md 3.3): copies the LDR texture into the swapchain back buffer or the render target's
// colour texture with a point sample. The LDR texture is RGBA8_SRGB, so the sample is linear: an *_SRGB target encodes
// it again in hardware and a float target keeps it linear. An RGBA8_UNORM target (every swapchain and the headless
// runtime's target, code sweep F400) stores display values the hardware does not encode, so the ENCODE_SRGB=1
// permutation encodes them here; pipeline_cache::blit picks the permutation by format.

#include "gpu_types.hlsli"
#include "fullscreen.hlsli"
#include "colour.hlsli"

#ifndef ENCODE_SRGB
    #define ENCODE_SRGB 0
#endif

Texture2D gSource : register(t0, space0);
SamplerState gPointClampSampler : register(s0, space0);

fullscreen_output vs_main(uint vertexId : SV_VertexID) {
    return fullscreen_vs(vertexId);
}

float4 ps_main(fullscreen_output input) : SV_Target0 {
    float4 colour = gSource.SampleLevel(gPointClampSampler, input.uv, 0.0);
#if ENCODE_SRGB
    colour.rgb = linear_to_srgb(colour.rgb);
#endif
    return colour;
}
