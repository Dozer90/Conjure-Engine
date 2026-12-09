// Where a local light's shadow is read (docs/design/02_renderer.md R9, 3.4): the receiver pushed toward the light
// along its normal, the cube face of a point light that holds that pushed point, its uv and reverse-Z depth in the
// face's atlas tile, a filter tap that leaves a cube face redirected to the face that holds the tap's world point,
// and the inset that keeps a bilinear comparison inside its own atlas tile. shadows.hlsli samples the atlas with it;
// tests/renderer/test_shadow_lookup_reference.cpp compiles it natively through tests/renderer/hlsl_shim.h and checks
// it against the renderer's own face matrices. Keep it in the subset the shim maps (float, float2, float3, float4,
// float4x4 indexing, uint, bool, structs, saturate, clamp, min, max, abs, dot, length, mul(float4, float4x4)), free
// of swizzles, textures and buffers.
//
// The includer defines, before including this file,
//     float4x4 shadow_tile_clip_from_world(uint tileIndex)
// returning the reverse-Z clip-from-world matrix of a shadow tile (gpu_shadow_tile::clipFromWorld). The matrices are
// glm's memory read transposed (row by row, common.hlsli and gpu_types.hlsli): a position transforms as
// mul(float4(p, 1), m), and the glm row r is float4(m[0][r], m[1][r], m[2][r], m[3][r]).
//
// A point light's six tiles are consecutive in the face order +X, -X, +Y, -Y, +Z, -Z (renderer
// shadows/local_light_projection.h CUBE_FACE_FORWARD), each a 90 degree perspective whose frustum is exactly the
// set of directions point_light_face picks it for. A receiver whose face were picked from any other point than the
// one projected could land outside that face's tile; a filter tap that crossed a face's edge and were clamped to it
// would read the edge texel in place of the neighbouring face. Both showed as a seam along the cube's edges.

#ifndef CONJURE_SHADOW_LOOKUP_HLSLI
#define CONJURE_SHADOW_LOOKUP_HLSLI

// One read of a shadow tile: which tile, where in it, and the receiver depth the stored depth is compared with.
struct shadow_lookup {
    uint tile;          // index of the shadow tile (gpu_shadow_tile) read
    float2 uv;          // uv inside the tile; [0, 1] on the tile
    float depth;        // reverse-Z depth of the point read in the tile's projection
};

// A local light's receiver: its normal-offset world position and the lookup of the tile that holds it.
struct shadow_receiver {
    float3 position;    // the receiver pushed toward the light along its normal
    uint tile;          // the spot's tile, or the tile of the point light's cube face that holds 'position'
    float2 uv;          // uv of 'position' in that tile (a point light's is in [0, 1]; a spot's may leave it)
    float depth;        // reverse-Z depth of 'position' in that tile
};

// Distance from a perspective light, along its tile's forward axis, of a reverse-Z depth (near maps to 1, far
// to 0).
float linearise_local_depth(float reverseZ, float nearPlane, float farPlane) {
    return nearPlane * farPlane / max(reverseZ * (farPlane - nearPlane) + nearPlane, 1e-6);
}

// The reverse-Z depth of a distance along a perspective light tile's forward axis: the inverse of
// linearise_local_depth.
float reverse_local_depth(float distance, float nearPlane, float farPlane) {
    return (nearPlane * farPlane / max(distance, 1e-6) - nearPlane) / (farPlane - nearPlane);
}

// A receiver pushed toward the light along its normal by normalOffsetTexels texels of texelWorldSize each.
float3 shadow_offset_position(
  float3 worldPosition,
  float3 worldNormal,
  float texelWorldSize,
  float normalOffsetTexels
) {
    return worldPosition + worldNormal * (texelWorldSize * normalOffsetTexels);
}

// Light-space position of a world point: uv in [0, 1] across the tile (or cascade) and its reverse-Z depth.
float3 shadow_project_position(float4x4 clipFromWorld, float3 position) {
    float4 clip = mul(float4(position, 1.0), clipFromWorld);
    float w = max(clip.w, 1e-6);
    return float3(clip.x / w * 0.5 + 0.5, 0.5 - clip.y / w * 0.5, clip.z / w);
}

bool inside_unit_square(float2 uv) {
    return uv.x >= 0.0 && uv.x <= 1.0 && uv.y >= 0.0 && uv.y <= 1.0;
}

// Atlas uv of a tile uv: remapped into the tile rectangle (u0, v0, u1, v1) and clamped half a texel inside it, so
// a bilinear comparison tap at the tile's edge reads only the tile's own edge texels and never the neighbouring
// tile, which belongs to another face or another light. 'texelSize' is one texel in tile uv.
float2 atlas_uv(float4 rect, float2 tileUv, float texelSize) {
    float inset = 0.5 * texelSize;
    float u = clamp(tileUv.x, inset, 1.0 - inset);
    float v = clamp(tileUv.y, inset, 1.0 - inset);
    return float2(rect.x + u * (rect.z - rect.x), rect.y + v * (rect.w - rect.y));
}

// The cube face (0 +X, 1 -X, 2 +Y, 3 -Y, 4 +Z, 5 -Z) of a direction from a point light: its largest axis, x before
// y before z on a tie. A direction on a face's edge lies on the edge of both faces' frusta, so a tie picks either
// correctly.
uint point_light_face(float3 lightToPoint) {
    float ax = abs(lightToPoint.x);
    float ay = abs(lightToPoint.y);
    float az = abs(lightToPoint.z);
    if (ax >= ay && ax >= az) {
        return lightToPoint.x > 0.0 ? 0 : 1;
    }
    if (ay >= az) {
        return lightToPoint.y > 0.0 ? 2 : 3;
    }
    return lightToPoint.z > 0.0 ? 4 : 5;
}

// The lookup of a world point in the point light's face that holds it. The point projects inside that face's
// frustum by construction; the uv is clamped to [0, 1] only against rounding on the face's edge.
shadow_lookup point_shadow_lookup(uint firstTile, float3 lightPosition, float3 position) {
    uint tile = firstTile + point_light_face(position - lightPosition);
    float3 projected = shadow_project_position(shadow_tile_clip_from_world(tile), position);
    shadow_lookup lookup = {tile, float2(saturate(projected.x), saturate(projected.y)), projected.z};
    return lookup;
}

// A local light's receiver: the surface point pushed toward the light along its normal by normalOffsetTexels
// texels (a texel spans texelPerDistance world units per unit of distance from the light, gpu_shadow_tile::params.w,
// the same on every face of a point light), projected into the spot's tile 'firstTile' (cube false) or into the
// point light's face picked from that pushed point, the very point the face's projection reads. A spot's receiver
// outside its tile (uv off [0, 1]) or past its range (depth <= 0) is the caller's to treat as unshadowed.
shadow_receiver local_shadow_receiver(
  bool cube,
  uint firstTile,
  float3 lightPosition,
  float3 worldPosition,
  float3 worldNormal,
  float texelPerDistance,
  float normalOffsetTexels
) {
    float distance = max(length(worldPosition - lightPosition), 1e-3);
    float texelWorldSize = texelPerDistance * distance;
    float3 position = shadow_offset_position(worldPosition, worldNormal, texelWorldSize, normalOffsetTexels);
    if (cube) {
        shadow_lookup lookup = point_shadow_lookup(firstTile, lightPosition, position);
        shadow_receiver pointReceiver = {position, lookup.tile, lookup.uv, lookup.depth};
        return pointReceiver;
    }
    float3 projected = shadow_project_position(shadow_tile_clip_from_world(firstTile), position);
    shadow_receiver spotReceiver = {position, firstTile, float2(projected.x, projected.y), projected.z};
    return spotReceiver;
}

// The world point at the same depth as 'position' in a perspective tile's projection whose tile uv is
// 'position's plus 'uvOffset'. A uv step (du, dv) is a clip step (2 du w, -2 dv w) at the point's clip w; the
// projection's x and y rows are perpendicular to its forward axis and to each other, so a step along each row,
// scaled by the row's squared length, moves that clip coordinate alone and keeps the depth.
float3 shadow_tap_position(float4x4 clipFromWorld, float3 position, float2 uvOffset) {
    float3 rowX = float3(clipFromWorld[0][0], clipFromWorld[1][0], clipFromWorld[2][0]);
    float3 rowY = float3(clipFromWorld[0][1], clipFromWorld[1][1], clipFromWorld[2][1]);
    float3 rowW = float3(clipFromWorld[0][3], clipFromWorld[1][3], clipFromWorld[2][3]);
    float w = dot(rowW, position) + clipFromWorld[3][3];
    float stepX = 2.0 * uvOffset.x * w / max(dot(rowX, rowX), 1e-12);
    float stepY = -2.0 * uvOffset.y * w / max(dot(rowY, rowY), 1e-12);
    return position + rowX * stepX + rowY * stepY;
}

// Where a filter tap 'uvOffset' (tile uv) away from the receiver 'centre' reads. A spot's tap (cube false) stays on
// its tile, where atlas_uv clamps it. A point light's tap stays on the centre's face while its uv does; past the
// face's edge it reads the face that holds the tap's world point (shadow_tap_position from the centre's
// normal-offset point), at that point's own uv and depth, so the filter continues across the cube's edges.
shadow_lookup local_shadow_tap(
  bool cube,
  uint firstTile,
  float3 lightPosition,
  shadow_receiver centre,
  float2 uvOffset
) {
    float2 uv = centre.uv + uvOffset;
    if (!cube || inside_unit_square(uv)) {
        shadow_lookup lookup = {centre.tile, uv, centre.depth};
        return lookup;
    }
    float3 position = shadow_tap_position(shadow_tile_clip_from_world(centre.tile), centre.position, uvOffset);
    return point_shadow_lookup(firstTile, lightPosition, position);
}

// A PCSS blocker that 'tap' read as 'stored' in its own tile, as the reverse-Z depth 'centre's tile holds for it.
// The blocker lies on the ray from the light to the tap's point, at the fraction stored / tap distance of the way
// along any face's axis, and the tap's point lies at the centre's distance along the centre's axis (the tap moved
// within the centre's depth plane). On the centre's own tile the stored depth is returned unchanged.
float local_shadow_blocker_depth(
  float stored,
  shadow_lookup tap,
  shadow_receiver centre,
  float nearPlane,
  float farPlane
) {
    if (tap.tile == centre.tile) {
        return stored;
    }
    float blockerDistance = linearise_local_depth(stored, nearPlane, farPlane);
    float fraction = blockerDistance / linearise_local_depth(tap.depth, nearPlane, farPlane);
    float centreDistance = linearise_local_depth(centre.depth, nearPlane, farPlane);
    return reverse_local_depth(fraction * centreDistance, nearPlane, farPlane);
}

#endif // CONJURE_SHADOW_LOOKUP_HLSLI
