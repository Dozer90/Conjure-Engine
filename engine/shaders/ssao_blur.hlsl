// Separable depth-aware blur of the half-resolution AO (docs/design/02_renderer.md R10): four taps
// along the axis given by gDrawFlags (0 horizontal, 1 vertical), weighted by depth proximity.
//
// The four taps are consecutive texels, i - 1 to i + 2, so the two passes cover a 4 x 4 block: every rotation of
// the GTAO pattern once, whose mean on an unoccluded surface is 1 while single rotations scatter by up to about
// 20 %. Two things would otherwise leave part of that scatter in the image as stripes: at the texture's borders
// the window slides inward instead of repeating the border texel, and a tap's depth is compared with the depth
// the surface through the centre texel has at that tap, not with the centre's own depth, so the taps of a floor
// receding steeply into the distance weigh alike. Device depth is affine in screen position on any plane under a
// perspective or orthographic projection, so the centre texel's depth gradient along the axis predicts every tap
// of the same plane exactly; the gradient comes from the side of the centre that changes less, so a depth edge on
// one side does not tilt the prediction.
//
// The horizontal pass keeps the unclamped visibility (R16_FLOAT in and out); the vertical pass clamps the mean,
// applies pow(ao, intensity) to it and writes the R8_UNORM term the forward pass reads.

#include "gpu_types.hlsli"

Texture2D<float> gAmbientOcclusionIn : register(t0, space0);
Texture2D<float> gDepth : register(t1, space0);
RWTexture2D<float> gAmbientOcclusionOut : register(u0, space0);

#define CONJURE_SSAO_BLUR_TAPS 4

// The device depth of an AO texel: the full-resolution texel the GTAO pass evaluated it at (ssao_gtao.hlsl).
float device_depth(int2 texel, uint2 viewportSize) {
    uint2 fullTexel = min(uint2(texel) * 2 + 1, viewportSize - 1);
    return gDepth.Load(int3(fullTexel, 0));
}

// Linear view depth of a device depth; the projection's depth does not depend on the position on the screen.
float linear_depth(float deviceDepth) {
    float4 view = mul(float4(0.0, 0.0, deviceDepth, 1.0), gView.viewFromClip);
    return -view.z / max(abs(view.w), 1e-6);
}

[numthreads(8, 8, 1)]
void cs_main(uint3 threadId : SV_DispatchThreadID) {
    uint2 viewportSize = max(uint2(gView.viewportSize.xy), uint2(1, 1));
    uint2 halfSize = max(viewportSize / 2, uint2(1, 1));
    if (threadId.x >= halfSize.x || threadId.y >= halfSize.y) {
        return;
    }
    bool vertical = (gDrawFlags & 1) != 0;
    int2 texel = int2(threadId.xy);
    int2 axis = vertical ? int2(0, 1) : int2(1, 0);
    int size = int(vertical ? halfSize.y : halfSize.x);
    int along = vertical ? texel.y : texel.x;

    // The window of consecutive texels, slid inside the texture at its borders (shorter only on a texture
    // narrower than the window).
    int first = clamp(along - 1, 0, max(size - CONJURE_SSAO_BLUR_TAPS, 0));
    int count = min(CONJURE_SSAO_BLUR_TAPS, size);

    float centreDepth = device_depth(texel, viewportSize);
    float gradient = 0.0;
    bool hasBefore = along > 0;
    bool hasAfter = along + 1 < size;
    float before = hasBefore ? centreDepth - device_depth(texel - axis, viewportSize) : 0.0;
    float after = hasAfter ? device_depth(texel + axis, viewportSize) - centreDepth : 0.0;
    if (hasBefore && hasAfter) {
        gradient = abs(before) < abs(after) ? before : after;
    } else if (hasBefore) {
        gradient = before;
    } else if (hasAfter) {
        gradient = after;
    }
    float centreLinear = linear_depth(centreDepth);
    float tolerance = max(centreLinear * 0.1, 1e-3);

    float sum = 0.0;
    float weightSum = 0.0;
    [unroll]
    for (int tap = 0; tap < CONJURE_SSAO_BLUR_TAPS; ++tap) {
        if (tap >= count) {
            break;
        }
        int offset = first + tap - along;
        int2 sampleTexel = texel + axis * offset;
        float predicted = linear_depth(centreDepth + gradient * float(offset));
        float sampleLinear = linear_depth(device_depth(sampleTexel, viewportSize));
        float weight = saturate(1.0 - abs(sampleLinear - predicted) / tolerance);
        sum += gAmbientOcclusionIn.Load(int3(sampleTexel, 0)) * weight;
        weightSum += weight;
    }
    float mean = weightSum > 0.0 ? sum / weightSum : gAmbientOcclusionIn.Load(int3(texel, 0));
    if (!vertical) {
        gAmbientOcclusionOut[threadId.xy] = mean;
        return;
    }
    // Intensity 0 turns the term off; pow(0, 0) is undefined on the GPU.
    float intensity = gView.ssaoParams.y;
    gAmbientOcclusionOut[threadId.xy] = intensity > 0.0 ? pow(saturate(mean), intensity) : 1.0;
}
