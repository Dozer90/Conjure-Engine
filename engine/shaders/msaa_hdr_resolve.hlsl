// MSAA HDR resolve (anti-aliasing design 2.2 decision 4, 2.3, 2.4). A box resolve of HDR samples lets a
// bright sample dominate the edge pixel, and after tonemap the edge aliases again, so each sample is
// weighted by 1 / (1 + max3(c) * exposure): its exposed brightness, the value tonemap will see. rgb and
// alpha are weighted alike. Samples are clamped to [0, 65504] (the RGBA16_FLOAT range) and a non-finite
// channel becomes 0 before it is weighed, so one bad sample cannot poison the pixel. A pixel whose
// samples are all equal is written as that sample, bit for bit.
//
// The dispatch must cover the whole target (ceil(size / 8) groups; the pass that issues it, msaa_hdr_resolve_pass
// in renderer/passes/msaa_resolve_pass.cpp, owns that); this shader only stops at the UAV's own size. Every
// pixel it reaches outside gView.viewportRect (x0, y0, x1, y1 in target pixels, x1 / y1 exclusive) is
// written 0, as the 1x path's whole-attachment clear leaves it: bloom's wide filter and tonemap's
// whole-texture uv never read stale pool contents.
//
// Exposure is the GPU exposure state adapted on the previous frame when VIEW_FLAG_AUTO_EXPOSURE is set,
// gView.nearFarExposure.z otherwise; the one-frame lag moves only the weights, not the image's exposure.
//
// Bindings (msaaResolve layout): t0 = msaa_hdr (RGBA16_FLOAT, N samples), t1 = exposure state,
// u0 = hdr (single-sample, RGBA16_FLOAT).

#include "gpu_types.hlsli"

Texture2DMS<float4> gMsaaHdr : register(t0, space0);
StructuredBuffer<gpu_exposure_state> gExposure : register(t1, space0);
RWTexture2D<float4> gHdr : register(u0, space0);

// The largest finite half-float.
#define CONJURE_HDR_MAX 65504.0

float sanitise_channel(float value) {
    if (isnan(value) || isinf(value)) {
        return 0.0;
    }
    return clamp(value, 0.0, CONJURE_HDR_MAX);
}

float4 sanitise_sample(float4 value) {
    return float4(
      sanitise_channel(value.r),
      sanitise_channel(value.g),
      sanitise_channel(value.b),
      sanitise_channel(value.a)
    );
}

float resolve_exposure() {
    float exposure = gView.nearFarExposure.z;
    if ((gView.flags.x & CONJURE_VIEW_FLAG_AUTO_EXPOSURE) != 0) {
        exposure = gExposure[0].exposure;
    }
    // A negative or NaN exposure would make a weight negative or NaN; 0 falls back to a box resolve.
    if (isnan(exposure) || exposure < 0.0) {
        return 0.0;
    }
    return min(exposure, CONJURE_HDR_MAX);
}

[numthreads(8, 8, 1)]
void cs_main(uint3 threadId : SV_DispatchThreadID) {
    uint targetWidth;
    uint targetHeight;
    gHdr.GetDimensions(targetWidth, targetHeight);
    if (threadId.x >= targetWidth || threadId.y >= targetHeight) {
        return;
    }
    float2 pixelCentre = float2(threadId.xy) + 0.5;
    float4 rect = gView.viewportRect;
    bool insideViewport = pixelCentre.x >= rect.x && pixelCentre.x < rect.z && pixelCentre.y >= rect.y
      && pixelCentre.y < rect.w;
    if (!insideViewport) {
        gHdr[threadId.xy] = float4(0.0, 0.0, 0.0, 0.0);
        return;
    }

    uint width;
    uint height;
    uint textureSamples;
    gMsaaHdr.GetDimensions(width, height, textureSamples);
    uint sampleCount = clamp(uint(gView.antiAliasingParams.x), 1, max(textureSamples, 1));
    float exposure = resolve_exposure();

    int2 pixel = int2(threadId.xy);
    float4 first = sanitise_sample(gMsaaHdr.Load(pixel, 0));
    bool allEqual = true;
    float firstWeight = 1.0 / (1.0 + max(first.r, max(first.g, first.b)) * exposure);
    float4 weightedSum = first * firstWeight;
    float weightSum = firstWeight;
    for (uint sampleIndex = 1; sampleIndex < sampleCount; ++sampleIndex) {
        float4 colour = sanitise_sample(gMsaaHdr.Load(pixel, sampleIndex));
        allEqual = allEqual && all(colour == first);
        float weight = 1.0 / (1.0 + max(colour.r, max(colour.g, colour.b)) * exposure);
        weightedSum += colour * weight;
        weightSum += weight;
    }
    if (allEqual) {
        gHdr[threadId.xy] = first;
        return;
    }
    gHdr[threadId.xy] = weightedSum / weightSum;
}
