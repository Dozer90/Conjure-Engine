// Tiled light culling over a multisampled depth buffer (docs/design/02_renderer.md R1, 3.3; anti-aliasing
// design 2.2 decisions 4 and 5). The culling itself is shared/light_cull.hlsli. Every sample of the pixel
// widens the tile's depth range: a far surface that covers only edge samples still bounds list A, so the
// local lights that reach it are not culled. The sample count comes from gView.antiAliasingParams.x and is
// clamped to the texture's own count, so a stale or zero constant never reads a sample that does not
// exist.

#include "gpu_types.hlsli"

Texture2DMS<float> gDepth : register(t0, space0);

// Every covered sample of the pixel, folded in; sky samples (depth 0) are skipped.
void tile_depth_range(uint2 pixel, inout uint minBits, inout uint maxBits) {
    uint width;
    uint height;
    uint textureSamples;
    gDepth.GetDimensions(width, height, textureSamples);
    uint sampleCount = clamp(uint(gView.antiAliasingParams.x), 1, max(textureSamples, 1));
    for (uint sampleIndex = 0; sampleIndex < sampleCount; ++sampleIndex) {
        float depth = gDepth.Load(int2(pixel), sampleIndex);
        if (depth > 0.0) {
            minBits = min(minBits, asuint(depth));
            maxBits = max(maxBits, asuint(depth));
        }
    }
}

#include "light_cull.hlsli"
