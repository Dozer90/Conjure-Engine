// Shared by the mesh and sprite selection mask programs. The mask has its own depth attachment,
// so an occluder only changes the sign of the winning group. It cannot cut a hole in its outline.

#ifndef CONJURE_SELECTION_HLSLI
#define CONJURE_SELECTION_HLSLI

// Evaluate derivatives before any per-pixel discard. One scene pixel spans gDrawParam0 mask samples.
float2 selection_depth_slope(float depth) {
    return float2(ddx(depth), ddy(depth)) * gDrawParam0;
}

float selection_group(float group, float4 position, float2 slope) {
    if (gDrawParam1 == 0.0) {
        return group;
    }
    // Reverse Z. A floor meeting a box can win the resolved depth in a pixel crossed by their contact
    // line. Only an occluder in front of the selected plane over the whole neighbourhood hides the line.
    float2 samplePixel = position.xy / gDrawParam0;
    int2 lastPixel = int2(gView.viewportSize.xy) - 1;
    float halfPixel = 0.5 * (abs(slope.x) + abs(slope.y));
    float epsilon = max(0.0000001, position.z * 0.000001);
    float distanceScale = position.z;
    if (gView.clipFromView[3][3] != 0.0) {
        // Orthographic depth is linear. Limit the reach to 2% of the distance from the camera, too.
        float nearPlane = gView.nearFarExposure.x;
        float range = gView.nearFarExposure.y - nearPlane;
        distanceScale = min(distanceScale, 1.0 - position.z + nearPlane / range);
    }
    float limit = 0.02 * distanceScale;
    for (int y = -1; y <= 1; ++y) {
        for (int x = -1; x <= 1; ++x) {
            int2 pixel = clamp(int2(samplePixel) + int2(x, y), int2(0, 0), lastPixel);
            float sceneDepth = CONJURE_SELECTION_DEPTH.Load(int3(pixel, 0));
            // The nearest MSAA sample can be another half pixel along the slope in both axes.
            float allowance = dot(slope, float2(pixel) + 0.5 - samplePixel) + halfPixel;
            if (sceneDepth == 0.0 || sceneDepth <= position.z + min(allowance, limit) + epsilon) {
                return group;
            }
        }
    }
    return -group;
}

#endif // CONJURE_SELECTION_HLSLI
