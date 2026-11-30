// Tiled light culling over a single-sample depth buffer (docs/design/02_renderer.md R1, 3.3). The
// culling itself is shared/light_cull.hlsli; this program reads one depth per pixel. The multisampled
// twin is light_cull_msaa.hlsl.

#include "gpu_types.hlsli"

Texture2D<float> gDepth : register(t0, space0);

// The pixel's one depth, folded in when it is not sky.
void tile_depth_range(uint2 pixel, inout uint minBits, inout uint maxBits) {
    float depth = gDepth.Load(int3(pixel, 0));
    if (depth > 0.0) {
        minBits = min(minBits, asuint(depth));
        maxBits = max(maxBits, asuint(depth));
    }
}

#include "light_cull.hlsli"
