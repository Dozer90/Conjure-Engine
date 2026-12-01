// MSAA depth and normal resolve (anti-aliasing design 2.2 decision 4, 2.3, 2.4). A fullscreen triangle
// over the view's viewport turns the multisampled prepass outputs into the single-sample depth and
// view_normals every later pass reads (SSAO, render-target depth read-back). Each pixel takes its
// closest sample, the largest reverse-Z depth, and writes that same sample's octahedral normal, so
// depth and normal always describe one surface. Sky samples (depth 0) lose to any geometry; a pixel
// that is sky on every sample keeps depth 0 and the first sample's normal. Ties keep the lower sample
// index. The pass that draws this, msaa_depth_resolve_pass (renderer/passes/msaa_resolve_pass.cpp), must clear
// both outputs over the whole attachment first, so nothing outside the viewport is left stale: this shader
// writes only the pixels it covers.
//
// Bindings (fullscreen layout): t0 = msaa_depth (D32 viewed as R32_FLOAT), t1 = msaa_normals
// (RG16_SNORM). Depth test Always with writes on.

#include "gpu_types.hlsli"
#include "fullscreen.hlsli"

Texture2DMS<float> gMsaaDepth : register(t0, space0);
Texture2DMS<float2> gMsaaNormals : register(t1, space0);

struct depth_resolve_output {
    float2 normal : SV_Target0;
    float depth : SV_Depth;
};

fullscreen_output vs_main(uint vertexId : SV_VertexID) {
    return fullscreen_vs(vertexId);
}

depth_resolve_output ps_main(fullscreen_output input) {
    int2 pixel = int2(input.position.xy);
    uint width;
    uint height;
    uint textureSamples;
    gMsaaDepth.GetDimensions(width, height, textureSamples);
    uint sampleCount = clamp(uint(gView.antiAliasingParams.x), 1, max(textureSamples, 1));

    float closestDepth = gMsaaDepth.Load(pixel, 0);
    uint closestSample = 0;
    for (uint sampleIndex = 1; sampleIndex < sampleCount; ++sampleIndex) {
        float depth = gMsaaDepth.Load(pixel, sampleIndex);
        if (depth > closestDepth) {
            closestDepth = depth;
            closestSample = sampleIndex;
        }
    }

    depth_resolve_output output;
    output.normal = gMsaaNormals.Load(pixel, closestSample);
    output.depth = closestDepth;
    return output;
}
