// Auto-exposure histogram (docs/design/02_renderer.md R11, 3.8): 256 bins over the EV100 of a pixel's luminance,
// log2(L * 100 / 12.5), in [minEv100, maxEv100], accumulated through groupshared atomics, one 16x16 group per 16x16
// pixels of the view's viewport. The viewport rectangle comes through the push constants: origin in
// gDrawFirstInstance / gDrawFlags, size as the bit patterns of gDrawParam0 / gDrawParam1.
//
// Only pixels something drew into count (#416): the HDR alpha is the coverage, 0 exactly where nothing drew, and
// counting those as black brightened every picture with much empty space around it until it was white. The HDR
// colour is premultiplied by that coverage, so a see-through surface over nothing is metered by its own colour,
// rgb / alpha. Every pixel counts once whatever its coverage: a weight of up to 255 a pixel would overflow the 32
// bits of exposure_adapt.hlsl's percentiles at 1920x1080.

#include "gpu_types.hlsli"
#include "colour.hlsli"

Texture2D gHdr : register(t0, space0);
RWStructuredBuffer<uint> gHistogram : register(u0, space0);

groupshared uint sBins[CONJURE_EXPOSURE_HISTOGRAM_BINS];

[numthreads(16, 16, 1)]
void cs_main(uint3 threadId : SV_DispatchThreadID, uint groupIndex : SV_GroupIndex) {
    sBins[groupIndex] = 0;
    GroupMemoryBarrierWithGroupSync();

    uint2 origin = uint2(gDrawFirstInstance, gDrawFlags);
    uint2 size = uint2(asuint(gDrawParam0), asuint(gDrawParam1));
    if (threadId.x < size.x && threadId.y < size.y) {
        float4 hdr = gHdr.Load(int3(origin + threadId.xy, 0));
        if (hdr.a > 0.0) {
            float lum = max(luminance(hdr.rgb / hdr.a), 1e-6);
            float minEv = gView.exposureParams.w;
            float maxEv = gView.exposureParams2.x;
            float ev = log2(lum * 100.0 / 12.5);
            float normalised = saturate((ev - minEv) / max(maxEv - minEv, 1e-3));
            uint bin = uint(normalised * float(CONJURE_EXPOSURE_HISTOGRAM_BINS - 1) + 0.5);
            InterlockedAdd(sBins[bin], 1);
        }
    }
    GroupMemoryBarrierWithGroupSync();

    uint count = sBins[groupIndex];
    if (count > 0) {
        InterlockedAdd(gHistogram[groupIndex], count);
    }
}
