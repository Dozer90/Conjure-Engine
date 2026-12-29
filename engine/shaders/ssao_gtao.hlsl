// GTAO (docs/design/02_renderer.md R10, 3.7): half-resolution horizon search with 2 slices x 4 steps
// per side (shared/gtao.hlsli), a fixed 4x4 interleaved rotation pattern, a thickness heuristic and a
// cosine-weighted visibility integral. The visibility is written unclamped to an R16_FLOAT texture: the blur averages
// it over the pattern's 16 rotations, then clamps the mean and applies pow(ao, intensity). The pattern does not
// change from frame to frame: v1 has no temporal filter to average a frame cycle (R10, R23), so a cycle would only
// make an unchanged scene shimmer (#260).

#include "gpu_types.hlsli"
#include "octahedral.hlsli"
#include "noise.hlsli"

Texture2D<float> gDepth : register(t0, space0);
Texture2D<float2> gViewNormals : register(t1, space0);
CONJURE_IMAGE_FORMAT_R16F
RWTexture2D<float> gAmbientOcclusion : register(u0, space0);
CONJURE_IMAGE_FORMAT_R16F
RWTexture2D<float> gViewDepthOut : register(u1, space0);    // linear view depth of the AO texel (bilateral upsample)

// The view-space position of the depth texel centred on 'pixel' (full-resolution pixels), for gtao.hlsli.
float3 gtao_view_position(float2 pixel) {
    float depth = gDepth.Load(int3(int2(pixel), 0));
    float2 uv = pixel * gView.viewportSize.zw;
    float2 ndc = float2(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0);
    float4 view = mul(float4(ndc, depth, 1.0), gView.viewFromClip);
    return view.xyz / max(abs(view.w), 1e-6) * (view.w < 0.0 ? -1.0 : 1.0);
}

#include "gtao.hlsli"

[numthreads(8, 8, 1)]
void cs_main(uint3 threadId : SV_DispatchThreadID) {
    uint2 viewportSize = max(uint2(gView.viewportSize.xy), uint2(1, 1));
    uint2 halfSize = max(viewportSize / 2, uint2(1, 1));
    if (threadId.x >= halfSize.x || threadId.y >= halfSize.y) {
        return;
    }
    // The AO texel covers the full-resolution texels 2i and 2i + 1 along each axis; it is evaluated at the
    // second, the one a point sample at the AO texel's centre reads, with that texel's own depth and normal.
    uint2 texel = min(threadId.xy * 2 + 1, viewportSize - 1);
    float depth = gDepth.Load(int3(texel, 0));
    if (depth <= 0.0) {
        gAmbientOcclusion[threadId.xy] = 1.0;
        gViewDepthOut[threadId.xy] = gView.nearFarExposure.y;
        return;
    }
    float2 pixel = float2(texel) + 0.5;
    float3 position = gtao_view_position(pixel);
    gViewDepthOut[threadId.xy] = -position.z;
    float3 normal = octahedral_decode(gViewNormals.Load(int3(texel, 0)));

    float noise = ordered_dither_4x4(threadId.xy);
    gAmbientOcclusion[threadId.xy] = gtao_visibility(
      pixel,
      float2(viewportSize),
      float2(halfSize),
      position,
      normal,
      gView.clipFromView[1][1],
      gView.ssaoParams.x,
      gView.ssaoParams.z,
      noise,
      gView.clipFromView[3][3] != 0.0
    );
}
