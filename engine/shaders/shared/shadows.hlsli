// Shadow filtering (docs/design/02_renderer.md R9, 3.4): HARD (one comparison tap), PCF (16-tap
// Poisson disk rotated by interleaved gradient noise) and PCSS (16-tap blocker search, penumbra
// estimate, 16-tap PCF with the estimated radius) for the directional cascades and the local-light
// atlas alike. Every shadow map is reverse-Z (near = 1). NVRHI's comparison samplers compare with
// Less on every backend, which under reverse-Z answers 1 when the receiver is farther from the light
// than the stored occluder, i.e. shadowed: shadow_tap() inverts that so a receiver passes when it is
// at least as close as the occluder. The receiver is pushed toward the light along its normal by
// normalOffsetTexels texels.
//
// PCSS penumbrae are estimated in world units and converted to texels:
//   cascades (orthographic sun of angular radius A): penumbra = (receiver - blocker distance) * A,
//     depths linear in the light volume (depth range = 1 / |z row of clipFromWorld|);
//   atlas tiles (perspective lights of source radius R): penumbra = (dReceiver - dBlocker) * R /
//     dBlocker with the reverse-Z depths linearised from the tile's near plane and the light's range.
// Both search and filter radii are clamped to CONJURE_PCSS_MAX_RADIUS_TEXELS.
//
// Where a local light is read (the receiver's tile, a point light's cube face, filter taps that cross a face's
// edge, the half-texel inset inside an atlas tile) is shadow_lookup.hlsli. The includer defines, before including
// this file,
//     gpu_shadow_tile shadow_tile_at(uint tileIndex)
// returning a shadow tile record (forward_pbr.hlsl reads gShadowTiles), and the four reads of the shadow maps:
//     float shadow_cascade_compare(float3 location, float depth)   comparison tap of the cascade array
//     float shadow_cascade_depth(float3 location)                  stored depth of the cascade array, point sampled
//     float shadow_atlas_compare(float2 location, float depth)     comparison tap of the local-light atlas
//     float shadow_atlas_depth(float2 location)                    stored depth of the atlas, point sampled
// The maps and their samplers are reached through these hooks rather than passed in as parameters: glslang
// stores a texture or sampler parameter into a function-local variable, which Vulkan SPIR-V does not allow
// (VUID-StandaloneSpirv-OpTypeImage-06924) and which only the SPIR-V optimizer's legalisation, absent from the
// fetched glslang, would remove.

#ifndef CONJURE_SHADOWS_HLSLI
#define CONJURE_SHADOWS_HLSLI

#include "gpu_types.hlsli"
#include "noise.hlsli"

// The hook shadow_lookup.hlsli reads tile matrices through.
float4x4 shadow_tile_clip_from_world(uint tileIndex) {
    return shadow_tile_at(tileIndex).clipFromWorld;
}

#include "shadow_lookup.hlsli"

static const float2 CONJURE_POISSON_DISK[16] = {
    float2(-0.94201624, -0.39906216), float2(0.94558609, -0.76890725), float2(-0.09418410, -0.92938870),
    float2(0.34495938, 0.29387760),   float2(-0.91588581, 0.45771432), float2(-0.81544232, -0.87912464),
    float2(-0.38277543, 0.27676845),  float2(0.97484398, 0.75648379),  float2(0.44323325, -0.97511554),
    float2(0.53742981, -0.47373420),  float2(-0.26496911, -0.41893023), float2(0.79197514, 0.19090188),
    float2(-0.24188840, 0.99706507),  float2(-0.81409955, 0.91437590), float2(0.19984126, 0.78641367),
    float2(0.14383161, -0.14100790)
};

#define CONJURE_PCSS_MAX_RADIUS_TEXELS 8.0
#define CONJURE_PCSS_BLOCKER_EPSILON 1e-4

// One comparison tap as a lit factor (1 = lit): the Less comparison answers 1 when shadowed.
float shadow_tap_array(float3 location, float depth) {
    return 1.0 - shadow_cascade_compare(location, depth);
}

float shadow_tap(float2 location, float depth) {
    return 1.0 - shadow_atlas_compare(location, depth);
}

float2 rotate_tap(float2 tap, float angle) {
    float s = sin(angle);
    float c = cos(angle);
    return float2(tap.x * c - tap.y * s, tap.x * s + tap.y * c);
}

// Light-space position (uv in [0, 1], reverse-Z depth) of a receiver pushed toward the light along
// its normal by normalOffsetTexels texels of texelWorldSize each.
float3 shadow_project(float4x4 clipFromWorld, float3 worldPosition, float3 worldNormal, float texelWorldSize, float normalOffsetTexels) {
    float3 offsetPosition = shadow_offset_position(worldPosition, worldNormal, texelWorldSize, normalOffsetTexels);
    return shadow_project_position(clipFromWorld, offsetPosition);
}

// World extent of an orthographic light volume along its depth axis: the z row of the reverse-Z
// clip matrix scales by 1 / (far - near). HLSL reads the glm memory transposed (row by row, common.hlsli), so
// the glm row is the column [i][2].
float orthographic_depth_range(float4x4 clipFromWorld) {
    return 1.0 / max(length(float3(clipFromWorld[0][2], clipFromWorld[1][2], clipFromWorld[2][2])), 1e-6);
}

// Cascaded directional shadows: slice 'cascade' of the array texture, uv in [0, 1] covers the slice.
// texelWorld is the world size of one cascade texel, depthRangeWorld the volume's depth extent and
// sourceRadius the sun's angular radius (PCSS only).
float sample_cascade_filtered(
  float cascade,
  float3 lightSpace,
  float2 pixel,
  float texelSize,
  float texelWorld,
  float depthRangeWorld,
  float sourceRadius,
  float pcfRadiusTexels,
  uint filterMode
) {
    if (filterMode == CONJURE_SHADOW_FILTER_HARD) {
        return shadow_tap_array(float3(lightSpace.xy, cascade), lightSpace.z);
    }
    float angle = interleaved_gradient_noise(pixel) * 2.0 * CONJURE_PI;
    float radiusTexels = pcfRadiusTexels;
    if (filterMode == CONJURE_SHADOW_FILTER_PCSS) {
        // Blockers lie between the volume's near plane (depth 1) and the receiver: the search cone
        // of the sun's angular radius covers that distance.
        float receiverDistance = saturate(1.0 - lightSpace.z) * depthRangeWorld;
        float searchTexels = clamp(sourceRadius * receiverDistance / max(texelWorld, 1e-6), 1.0, CONJURE_PCSS_MAX_RADIUS_TEXELS);
        float blockerSum = 0.0;
        float blockerCount = 0.0;
        [unroll]
        for (int search = 0; search < 16; ++search) {
            float2 offset = rotate_tap(CONJURE_POISSON_DISK[search], angle) * searchTexels * texelSize;
            float stored = shadow_cascade_depth(float3(lightSpace.xy + offset, cascade));
            if (stored > lightSpace.z + CONJURE_PCSS_BLOCKER_EPSILON) {
                blockerSum += stored;
                blockerCount += 1.0;
            }
        }
        if (blockerCount <= 0.0) {
            return 1.0;
        }
        float blockerDistance = (blockerSum / blockerCount - lightSpace.z) * depthRangeWorld;
        float penumbraWorld = blockerDistance * sourceRadius;
        radiusTexels = clamp(penumbraWorld / max(texelWorld, 1e-6), 1.0, CONJURE_PCSS_MAX_RADIUS_TEXELS);
    }
    float radius = radiusTexels * texelSize;
    float sum = 0.0;
    [unroll]
    for (int tap = 0; tap < 16; ++tap) {
        float2 offset = rotate_tap(CONJURE_POISSON_DISK[tap], angle) * radius;
        sum += shadow_tap_array(float3(lightSpace.xy + offset, cascade), lightSpace.z);
    }
    return sum / 16.0;
}

// Atlas uv of a tap: in the receiver's tile, or in the tile a point light's tap crossed into.
float2 local_tap_atlas_uv(shadow_lookup tap, shadow_receiver centre, gpu_shadow_tile centreTile) {
    if (tap.tile == centre.tile) {
        return atlas_uv(centreTile.atlasRect, tap.uv, centreTile.params.x);
    }
    gpu_shadow_tile tapTile = shadow_tile_at(tap.tile);
    return atlas_uv(tapTile.atlasRect, tap.uv, tapTile.params.x);
}

// A wide point-light tap can fall behind the receiving surface, so even the floor itself becomes a blocker.
// Pull only those taps back to the receiver plane along their light ray. If the tap is a fraction t beyond
// the plane, its inverse distance grows by a factor of 1 + t. Reverse Z is inverse distance times a constant
// minus depthBase. The fraction is the same on either face, so use the depth in the face actually read.
float point_pcss_depth(float depth, float2 offset, float3 plane, float depthBase) {
    float beyond = max(dot(plane, float3(offset, 1.0)), 0.0);
    return min(1.0, depth + (depth + depthBase) * beyond);
}

// Local-light tiles (perspective, near plane CONJURE_LOCAL_SHADOW_NEAR_PLANE, far plane = the
// light's range) around the receiver 'centre' (local_shadow_receiver), whose record is 'centreTile'.
// tile.params: x texel size in tile uv, y source radius in world units, w world texel size per unit
// distance from the light; a point light's six faces share them. A spot's taps stay on its tile
// (cube false); a point light's taps past a face's edge read the neighbouring face (local_shadow_tap).
float sample_local_filtered(
  bool cube,
  uint firstTile,
  float3 lightPosition,
  float3 worldPosition,
  float3 normal,
  shadow_receiver centre,
  gpu_shadow_tile centreTile,
  float2 pixel,
  float farPlane,
  float pcfRadiusTexels,
  uint filterMode
) {
    float texelSize = centreTile.params.x;
    float2 tileTexel = float2(texelSize, texelSize);
    if (filterMode == CONJURE_SHADOW_FILTER_HARD) {
        return shadow_tap(atlas_uv(centreTile.atlasRect, centre.uv, texelSize), centre.depth);
    }

    float angle = interleaved_gradient_noise(pixel) * 2.0 * CONJURE_PI;
    float radiusTexels = pcfRadiusTexels;
    float3 plane = float3(0.0, 0.0, 0.0);
    float depthBase = 0.0;
    if (filterMode == CONJURE_SHADOW_FILTER_PCSS) {
        float nearPlane = CONJURE_LOCAL_SHADOW_NEAR_PLANE;
        float receiverDistance = linearise_local_depth(centre.depth, nearPlane, farPlane);
        if (cube) {
            // In a 90 degree face a uv offset moves the tap by twice the face distance along right and
            // down (shadow_tap_position). Project onto the normal and allow for the existing normal offset.
            float2 axes = mul(float4(normal, 0.0), centreTile.clipFromWorld).xy;
            float2 slope = float2(-axes.x, axes.y) * (2.0 * receiverDistance);
            float lift = dot(centre.position - worldPosition, normal);
            plane = float3(slope, -lift) / max(dot(lightPosition - worldPosition, normal), 1e-6);
            depthBase = nearPlane / (farPlane - nearPlane);
        }
        float sourceRadius = centreTile.params.y;
        float texelPerDistance = max(centreTile.params.w, 1e-6);
        // The light disc seen from the receiver spans sourceRadius / receiverDistance radians; a
        // texel spans texelPerDistance radians.
        float searchTexels = clamp(sourceRadius / (receiverDistance * texelPerDistance), 1.0, CONJURE_PCSS_MAX_RADIUS_TEXELS);
        float blockerSum = 0.0;
        float blockerCount = 0.0;
        [unroll]
        for (int search = 0; search < 16; ++search) {
            float2 offset = rotate_tap(CONJURE_POISSON_DISK[search], angle) * searchTexels * tileTexel;
            shadow_lookup searchTap = local_shadow_tap(cube, firstTile, lightPosition, centre, offset);
            float stored = shadow_atlas_depth(local_tap_atlas_uv(searchTap, centre, centreTile));
            float searchDepth = cube ? point_pcss_depth(searchTap.depth, offset, plane, depthBase) : searchTap.depth;
            if (stored > searchDepth + CONJURE_PCSS_BLOCKER_EPSILON) {
                blockerSum += local_shadow_blocker_depth(stored, searchTap, centre, nearPlane, farPlane);
                blockerCount += 1.0;
            }
        }
        if (blockerCount <= 0.0) {
            return 1.0;
        }
        float blockerDistance = linearise_local_depth(blockerSum / blockerCount, nearPlane, farPlane);
        // Design 3.4: penumbra = (dReceiver - dBlocker) * sourceRadius / dBlocker, in world units at
        // the receiver, where one texel covers texelPerDistance * dReceiver.
        float penumbraWorld = max(receiverDistance - blockerDistance, 0.0) * sourceRadius / max(blockerDistance, nearPlane);
        radiusTexels = clamp(penumbraWorld / (texelPerDistance * receiverDistance), 1.0, CONJURE_PCSS_MAX_RADIUS_TEXELS);
    }
    float sum = 0.0;
    [unroll]
    for (int tap = 0; tap < 16; ++tap) {
        float2 offset = rotate_tap(CONJURE_POISSON_DISK[tap], angle) * radiusTexels * tileTexel;
        shadow_lookup filterTap = local_shadow_tap(cube, firstTile, lightPosition, centre, offset);
        float filterDepth = cube && filterMode == CONJURE_SHADOW_FILTER_PCSS
          ? point_pcss_depth(filterTap.depth, offset, plane, depthBase) : filterTap.depth;
        sum += shadow_tap(local_tap_atlas_uv(filterTap, centre, centreTile), filterDepth);
    }
    return sum / 16.0;
}

#endif // CONJURE_SHADOWS_HLSLI
