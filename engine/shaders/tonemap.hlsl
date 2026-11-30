// Tonemap (docs/design/02_renderer.md R11, 3.8): colour = hdr * exposure + bloom * intensity, then
// the operator chosen by gView.postProcess.y. Exposure comes from the GPU exposure state in automatic
// mode and from the view constants in manual mode or with NO_POST_PROCESS (exposure 1, operator NONE).
// The LDR target is RGBA8_SRGB, so the hardware applies the sRGB OETF.
//
// Every view runs this pass, post-processed or not, and it writes the view's final image (straight into an
// RGBA8_SRGB target, or into the LDR texture the blit copies into the swapchain or another target format). That
// image is opaque: alpha 1 on every pixel of the view's viewport, so a screenshot, and read_back of a target the
// views cover, hold what the window shows (this pass and the blit draw only inside the viewport, so pixels of a
// target outside every view's viewport are not written). The HDR alpha (0 where nothing drew, the blended
// coverage elsewhere, 1 under a solid surface or the sky) is not passed on: it is the coverage by which the
// view's background colour (render_view::background, linear in gView.exposureParams2.yzw) shows through, added
// after the tonemap curve so the background is never exposed, bloomed or tonemapped (the HDR colour is
// premultiplied, so this is "over" in display space; bloom spilling past an object still adds to it). The SCREEN
// sprites drawn afterwards blend over the opaque image with premultiplied alpha, which keeps it at 1.
//
// The one exception is a view with view_flags::KEEP_COVERAGE_ALPHA (CONJURE_VIEW_FLAG_KEEP_COVERAGE_ALPHA): the
// editor's Scene panel, which shows its picture over a themed backdrop and grid of its own. Its image keeps the
// coverage as its alpha (0 where nothing drew) and no background is added, so the backdrop shows there.

#include "gpu_types.hlsli"
#include "fullscreen.hlsli"
#include "tonemap.hlsli"

Texture2D gHdr : register(t0, space0);
Texture2D gBloom : register(t1, space0);
StructuredBuffer<gpu_exposure_state> gExposure : register(t2, space0);
SamplerState gLinearClampSampler : register(s0, space0);
SamplerState gPointClampSampler : register(s1, space0);

fullscreen_output vs_main(uint vertexId : SV_VertexID) {
    return fullscreen_vs(vertexId);
}

float4 ps_main(fullscreen_output input) : SV_Target0 {
    float4 hdr = gHdr.SampleLevel(gPointClampSampler, input.uv, 0.0);
    float exposure = gView.nearFarExposure.z;
    if ((gView.flags.x & CONJURE_VIEW_FLAG_AUTO_EXPOSURE) != 0) {
        exposure = gExposure[0].exposure;
    }
    float3 colour = hdr.rgb * exposure;
    if ((gView.flags.x & CONJURE_VIEW_FLAG_BLOOM) != 0) {
        colour += gBloom.SampleLevel(gLinearClampSampler, input.uv, 0.0).rgb * gView.postProcess.x * exposure;
    }
    float3 mapped = apply_tonemap(colour, gView.postProcess.y, gView.postProcess.z, gView.postProcess.w);
    if ((gView.flags.x & CONJURE_VIEW_FLAG_KEEP_COVERAGE_ALPHA) != 0) {
        return float4(mapped, saturate(hdr.a));
    }
    mapped += gView.exposureParams2.yzw * (1.0 - saturate(hdr.a));
    return float4(mapped, 1.0);
}
