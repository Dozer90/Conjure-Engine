// How a Post Process Volume's tint in the Scene view follows its shape (docs/design/02_renderer.md). selection_edge.hlsl
// draws the tint with these functions, and tests/renderer/test_volume_tint_reference.cpp compiles this file natively
// through tests/renderer/hlsl_shim.h and holds them to region_weight(), which blends the volume's effects.
//
// Positions and rays are in the volume's own axes, relative to its centre, in world metres. A sphere has no half size
// and a positive radius, a box no radius.

#ifndef CONJURE_VOLUME_TINT_HLSLI
#define CONJURE_VOLUME_TINT_HLSLI

// 1 inside the shape, falling smoothly to 0 where the fade ends, with rounded corners.
float volume_weight(float3 position, float3 halfSize, float radius, float fade) {
    float distanceOutside = length(max(abs(position) - halfSize, 0.0)) - radius;
    if (fade <= 0.0) {
        return step(distanceOutside, 0.0);
    }
    return 1.0 - smoothstep(0.0, fade, distanceOutside);
}

// Closest point on a line to a box. Each slab contributes a squared distance outside its interval.
// On a miss the minimum lies between the first exit and last entry. Minimise those two quadratics,
// then include the third slab only if its interval excludes that minimum.
float closest_to_box(float3 origin, float3 ray, float3 halfSize) {
    float3 speed = max(abs(ray), 1e-12);
    float3 middle = -origin * (2.0 * step(0.0, ray) - 1.0);
    float3 enter = (middle - halfSize) / speed;
    float3 leave = (middle + halfSize) / speed;
    float lastIn = max(enter.x, max(enter.y, enter.z));
    float firstOut = min(leave.x, min(leave.y, leave.z));
    if (lastIn <= firstOut) {
        // Sample the interior. Rounding the entry back outside would punch holes at zero fade.
        return 0.5 * (lastIn + firstOut);
    }
    float3 weights = speed * speed;
    float3 entering = step(lastIn, enter);
    float3 exiting = step(leave, firstOut);
    float3 active = entering + exiting;
    float t = (dot(weights * entering, enter) + dot(weights * exiting, leave)) / dot(weights, active);
    // The first two always count. Rounding can put t just inside one of them, and without it a ray almost
    // parallel to the other slab would follow that slab's far entry out of the picture.
    float3 outside = weights * max(active, max(step(t, enter), step(leave, t)));
    return dot(outside, clamp(t, enter, leave)) / (outside.x + outside.y + outside.z);
}

// The boundaries that a view ray crosses on its way to 'stop', the surface behind the tint: one to a surface inside,
// two through the whole shape, a part of one in the fade, and none where the ray misses.
float volume_crossings(float3 origin, float3 ray, float stop, float3 halfSize, float radius, float fade) {
    float t = radius > 0.0 ? -dot(origin, ray) : closest_to_box(origin, ray, halfSize);
    float peak = volume_weight(origin + ray * clamp(t, 0.0, stop), halfSize, radius, fade);
    float startWeight = volume_weight(origin, halfSize, radius, fade);
    float endWeight = volume_weight(origin + ray * stop, halfSize, radius, fade);
    return max(0.0, 2.0 * peak - startWeight - endWeight);
}

// The same for a flat view. Its camera stands in the scene, but it looks at the shape from outside: the side that the
// ray starts behind counts as well.
float volume_crossings_flat(float3 origin, float3 ray, float stop, float3 halfSize, float radius, float fade) {
    return volume_crossings(origin, ray, stop, halfSize, radius, fade) + volume_weight(origin, halfSize, radius, fade);
}

// Each crossing covers 15 % of what lies behind it, so two cover 1 - .85 squared.
float volume_opacity(float crossings) {
    return 1.0 - pow(0.85, crossings);
}

#endif // CONJURE_VOLUME_TINT_HLSLI
