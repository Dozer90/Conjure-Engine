// View-space sides of a screen tile. Compiled natively too, by tests/renderer/test_light.cpp.
#ifndef CONJURE_LIGHT_TILE_HLSLI
#define CONJURE_LIGHT_TILE_HLSLI

struct light_tile {
    float4 sides[4];
};

// The left side needs clip.x >= edge * clip.w. Take the complete columns of the row-vector
// projection so an off-centre lens or jitter moves the tile with the image. Reverse the inequality
// for right and top. Scale the offset too so the signed distance and sphere radius agree in metres.
float4 tile_side_plane(int axis, float direction, float edge, float4x4 clipFromView) {
    float signedEdge = direction * edge;
    float3 normal = float3(
        direction * clipFromView[0][axis] - signedEdge * clipFromView[0][3],
        direction * clipFromView[1][axis] - signedEdge * clipFromView[1][3],
        direction * clipFromView[2][axis] - signedEdge * clipFromView[2][3]
    );
    float offset = direction * clipFromView[3][axis] - signedEdge * clipFromView[3][3];
    float inverseLength = 1.0f / length(normal);
    return float4(normal * inverseLength, offset * inverseLength);
}

light_tile light_tile_planes(float4x4 clipFromView, float2 topLeft, float2 bottomRight) {
    light_tile tile;
    tile.sides[0] = tile_side_plane(0, 1.0f, topLeft.x, clipFromView);
    tile.sides[1] = tile_side_plane(0, -1.0f, bottomRight.x, clipFromView);
    tile.sides[2] = tile_side_plane(1, -1.0f, topLeft.y, clipFromView);
    tile.sides[3] = tile_side_plane(1, 1.0f, bottomRight.y, clipFromView);
    return tile;
}

bool sphere_inside(float4 plane, float3 centre, float radius) {
    return dot(float3(plane.x, plane.y, plane.z), centre) + plane.w >= -radius;
}

#endif // CONJURE_LIGHT_TILE_HLSLI
