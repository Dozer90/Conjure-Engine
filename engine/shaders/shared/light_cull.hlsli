// Tiled light culling (docs/design/02_renderer.md R1, 3.3): one 16x16 thread group per screen tile
// builds two lists of local lights: list A bounded by the tile's min / max depth (opaque shading) and
// list B unbounded (blended meshes). Directional lights are not listed; the forward shader loops
// over them directly.
//
// The body is shared by two programs that differ only in how a pixel's depth is read: light_cull.hlsl
// (single-sample depth) and light_cull_msaa.hlsl (every sample of a multisampled depth). Compute
// programs take no defines and ALPHA_MASK is the only permutation axis (R7), so the sample count is a
// program, not a permutation. The includer declares its depth texture at t0 and defines, before it
// includes this file,
//
//     void tile_depth_range(uint2 pixel, inout uint minBits, inout uint maxBits)
//
// which folds asuint() of every covered reverse-Z depth of the pixel into minBits / maxBits and
// leaves both untouched when the pixel holds only sky (depth 0). asuint keeps the order of positive
// floats, so the bit patterns compare as the depths do.

#ifndef CONJURE_LIGHT_CULL_HLSLI
#define CONJURE_LIGHT_CULL_HLSLI

#include "gpu_types.hlsli"
#include "light_tile.hlsli"

StructuredBuffer<gpu_light> gLights : register(t1, space0);
RWStructuredBuffer<uint> gTileLists : register(u0, space0);

groupshared uint sMinDepthBits;
groupshared uint sMaxDepthBits;
groupshared uint sCountA;
groupshared uint sCountB;
groupshared uint sListA[CONJURE_MAX_LIGHTS_PER_TILE];
groupshared uint sListB[CONJURE_MAX_LIGHTS_PER_TILE];

float2 tile_ndc(float2 pixel) {
    return float2(pixel.x * gView.viewportSize.z * 2.0 - 1.0, 1.0 - pixel.y * gView.viewportSize.w * 2.0);
}

// View-space position of a pixel at a reverse-Z depth.
float3 view_position(float2 pixel, float depth) {
    float2 ndc = tile_ndc(pixel);
    float4 view = mul(float4(ndc, depth, 1.0), gView.viewFromClip);
    return view.xyz / max(abs(view.w), 1e-6) * (view.w < 0.0 ? -1.0 : 1.0);
}

[numthreads(CONJURE_LIGHT_TILE_SIZE, CONJURE_LIGHT_TILE_SIZE, 1)]
void cs_main(uint3 groupId : SV_GroupID, uint3 threadId : SV_DispatchThreadID, uint groupIndex : SV_GroupIndex) {
    if (groupIndex == 0) {
        sMinDepthBits = 0xFFFFFFFF;
        sMaxDepthBits = 0;
        sCountA = 0;
        sCountB = 0;
    }
    GroupMemoryBarrierWithGroupSync();

    // The pixel is the dispatch id clamped to the view, whose size the depth texture has. Forward's tile index
    // comes from SV_Position in a texture of the same size, so the two agree wherever the view goes in its target.
    uint2 size = uint2(gView.viewportSize.xy);
    uint2 pixel = min(threadId.xy, size - 1);
    uint pixelMinBits = 0xFFFFFFFF;
    uint pixelMaxBits = 0;
    tile_depth_range(pixel, pixelMinBits, pixelMaxBits);
    if (pixelMaxBits != 0) {
        // Reverse-Z: larger depth is closer.
        InterlockedMin(sMinDepthBits, pixelMinBits);
        InterlockedMax(sMaxDepthBits, pixelMaxBits);
    }
    GroupMemoryBarrierWithGroupSync();

    float farDepth = asfloat(sMinDepthBits);
    float nearDepth = asfloat(sMaxDepthBits);
    bool hasGeometry = sMaxDepthBits != 0;
    float nearZ = hasGeometry ? -view_position(float2(pixel) + 0.5, nearDepth).z : gView.nearFarExposure.x;
    float farZ = hasGeometry ? -view_position(float2(pixel) + 0.5, farDepth).z : gView.nearFarExposure.y;

    float2 tileMin = float2(groupId.xy * CONJURE_LIGHT_TILE_SIZE);
    float2 tileMax = tileMin + CONJURE_LIGHT_TILE_SIZE;
    light_tile tile = light_tile_planes(gView.clipFromView, tile_ndc(tileMin), tile_ndc(tileMax));

    uint lightCount = gView.counts.z;
    uint directionalCount = gView.counts.w;
    uint groupThreads = CONJURE_LIGHT_TILE_SIZE * CONJURE_LIGHT_TILE_SIZE;
    for (uint lightIndex = directionalCount + groupIndex; lightIndex < lightCount; lightIndex += groupThreads) {
        gpu_light light = gLights[lightIndex];
        float3 centre = mul(float4(light.positionRange.xyz, 1.0), gView.viewFromWorld).xyz;
        float radius = light.positionRange.w;
        bool inside = true;
        [unroll]
        for (int plane = 0; plane < 4; ++plane) {
            inside = inside && sphere_inside(tile.sides[plane], centre, radius);
        }
        if (!inside) {
            continue;
        }
        // Depth bounds in view space along -Z.
        float lightNear = -centre.z - radius;
        float lightFar = -centre.z + radius;
        bool insideDepth = lightFar >= nearZ && lightNear <= farZ;
        uint slot;
        if (insideDepth && hasGeometry) {
            InterlockedAdd(sCountA, 1, slot);
            if (slot < CONJURE_MAX_LIGHTS_PER_TILE) {
                sListA[slot] = lightIndex;
            }
        }
        if (lightFar >= gView.nearFarExposure.x) {
            InterlockedAdd(sCountB, 1, slot);
            if (slot < CONJURE_MAX_LIGHTS_PER_TILE) {
                sListB[slot] = lightIndex;
            }
        }
    }
    GroupMemoryBarrierWithGroupSync();

    uint tileIndex = groupId.y * gView.counts.x + groupId.x;
    uint base = tileIndex * CONJURE_TILE_LIST_STRIDE;
    uint countA = min(sCountA, CONJURE_MAX_LIGHTS_PER_TILE);
    uint countB = min(sCountB, CONJURE_MAX_LIGHTS_PER_TILE);
    if (groupIndex == 0) {
        gTileLists[base] = countA;
        gTileLists[base + CONJURE_TILE_LIST_B_OFFSET] = countB;
    }
    for (uint copy = groupIndex; copy < CONJURE_MAX_LIGHTS_PER_TILE; copy += groupThreads) {
        if (copy < countA) {
            gTileLists[base + 1 + copy] = sListA[copy];
        }
        if (copy < countB) {
            gTileLists[base + CONJURE_TILE_LIST_B_OFFSET + 1 + copy] = sListB[copy];
        }
    }
}

#endif // CONJURE_LIGHT_CULL_HLSLI
