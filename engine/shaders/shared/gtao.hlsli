// The GTAO estimator (docs/design/02_renderer.md R10, 3.7): per pixel, 2 slices x 4 horizon steps per side
// and the cosine-weighted visibility integral between the two horizons of each slice. ssao_gtao.hlsl feeds it
// the depth and normal of an AO texel; tests/renderer/test_gtao_reference.cpp compiles it natively through
// tests/renderer/hlsl_shim.h and runs it on analytic depth. Keep it in the subset the shim maps (float, float2,
// float3, structs, saturate, clamp, min, max, abs, lerp, floor, dot, cross, length, normalize, sin, cos, acos) and
// free of textures and view constants.
//
// The includer defines, before including this file,
//     float3 gtao_view_position(float2 pixel)
// returning the view-space position of the depth texel whose centre is 'pixel', in full-resolution pixels
// ((0.5, 0.5) is the first texel). View space looks down -Z with +Y up; screen pixels run +Y down.
//
// Angles in a slice are measured from the view vector V (surface to camera) and are positive toward the slice's
// +direction: the horizon found along +direction bounds the positive side, the one along -direction the
// negative side, and the normal's angle carries the same sign convention.

#ifndef CONJURE_GTAO_HLSLI
#define CONJURE_GTAO_HLSLI

#include "common.hlsli"

#define CONJURE_GTAO_SLICES 2
#define CONJURE_GTAO_STEPS 4
#define CONJURE_GTAO_MAX_RADIUS_PIXELS 128.0

// The native build (test_gtao_reference.cpp) defines this empty: C++ has no [unroll] attribute.
#ifndef CONJURE_GTAO_UNROLL
    #define CONJURE_GTAO_UNROLL [unroll]
#endif

// One slice: the plane through V and the view-space direction of a screen line through the pixel.
struct gtao_slice {
    float normalAngle;        // signed angle of the normal projected into the slice, positive toward +direction
    float cosNormal;          // cos(normalAngle)
    float projectedLength;    // length of the normal projected into the slice
    float weight;             // how far the slice plane turns around V per radian of screen angle
};

// 'sliceDirection' is the view-space direction of the screen line (z = 0). A screen direction cycling uniformly
// turns the slice plane around V non-uniformly when V is off the view axis: the plane's angle advances by
// |V.z| / (1 - dot(V, sliceDirection)^2) per radian of screen angle, a weight whose mean over the screen angles is
// exactly 1. Weighting each slice by it makes the estimate the hemisphere's integral wherever the pixel lies, so
// an unoccluded surface averages to 1 at the centre and at the edges of the screen alike.
gtao_slice gtao_make_slice(float3 normal, float3 view, float3 sliceDirection) {
    float alongView = dot(sliceDirection, view);
    float3 orthoDirection = sliceDirection - view * alongView;
    float orthoLengthSquared = max(1.0 - alongView * alongView, 1e-6);
    float3 axis = normalize(cross(orthoDirection, view));
    float3 projectedNormal = normal - axis * dot(normal, axis);
    float projectedLength = max(length(projectedNormal), 1e-4);
    float cosNormal = clamp(dot(projectedNormal, view) / projectedLength, -1.0, 1.0);
    float signNormal = dot(orthoDirection, projectedNormal) < 0.0 ? -1.0 : 1.0;
    float weight = abs(view.z) / orthoLengthSquared;
    gtao_slice slice = {signNormal * acos(cosNormal), cosNormal, projectedLength, weight};
    return slice;
}

// The cosine of the highest horizon from 'position' along 'pixelStep' (full-resolution pixels per step), starting
// at 'lowHorizonCos', the slice's tangent plane on that side. Each sample is snapped to the centre of the depth
// texel it falls in, so the position rebuilt there is that texel's own point and not a neighbour's depth at a
// shifted ray. A sample fades toward the tangent plane with its distance (the thickness heuristic), so a fading
// occluder lowers the horizon the same way whatever angle the surface is seen at, and a step past the screen ends
// the search with the horizon where the samples left it.
float gtao_horizon_cos(
  float3 position,
  float3 view,
  float2 pixel,
  float2 pixelStep,
  float2 viewportSize,
  float falloffRadius,
  float lowHorizonCos
) {
    float horizonCos = lowHorizonCos;
    CONJURE_GTAO_UNROLL
    for (int stepIndex = 1; stepIndex <= CONJURE_GTAO_STEPS; ++stepIndex) {
        float2 samplePixel = floor(pixel + pixelStep * float(stepIndex)) + 0.5;
        if (samplePixel.x < 0.0 || samplePixel.y < 0.0 || samplePixel.x > viewportSize.x
            || samplePixel.y > viewportSize.y) {
            break;
        }
        float3 delta = gtao_view_position(samplePixel) - position;
        float sampleDistance = length(delta);
        if (sampleDistance < 1e-5) {
            continue;
        }
        float sampleCos = dot(delta / sampleDistance, view);
        float falloff = saturate(1.0 - sampleDistance / falloffRadius);
        horizonCos = max(horizonCos, lerp(lowHorizonCos, sampleCos, falloff));
    }
    return horizonCos;
}

// The slice's cosine-weighted visibility between its horizons, given as cosines from V along +direction and
// -direction (Jimenez et al. 2016, "Practical Real-Time Strategies for Accurate Indirect Occlusion", eq. 10).
// Not clamped to 1: a tilted unoccluded surface exceeds 1 in some slices and falls below in others, and only the
// mean over the slice angles is 1.
float gtao_slice_visibility(gtao_slice slice, float horizonCosPositive, float horizonCosNegative) {
    float negativeHorizon = -acos(clamp(horizonCosNegative, -1.0, 1.0));
    float positiveHorizon = acos(clamp(horizonCosPositive, -1.0, 1.0));
    negativeHorizon = slice.normalAngle + max(negativeHorizon - slice.normalAngle, -CONJURE_PI * 0.5);
    positiveHorizon = slice.normalAngle + min(positiveHorizon - slice.normalAngle, CONJURE_PI * 0.5);
    float sinNormal = sin(slice.normalAngle);
    float negativeArc = -cos(2.0 * negativeHorizon - slice.normalAngle) + slice.cosNormal
                        + 2.0 * negativeHorizon * sinNormal;
    float positiveArc = -cos(2.0 * positiveHorizon - slice.normalAngle) + slice.cosNormal
                        + 2.0 * positiveHorizon * sinNormal;
    return slice.projectedLength * 0.25 * (negativeArc + positiveArc);
}

// The world radius projected at 'viewDepth' in half-resolution pixels, clamped to CONJURE_GTAO_MAX_RADIUS_PIXELS.
// 'projectionScaleY' is clipFromView[1][1]; 'viewportHeight' is the full-resolution height.
float gtao_radius_pixels(float viewDepth, float projectionScaleY, float viewportHeight, float radius) {
    float projectedScale = projectionScaleY * viewportHeight * 0.5 / max(viewDepth, 1e-3);
    return min(radius * projectedScale * 0.5, CONJURE_GTAO_MAX_RADIUS_PIXELS);
}

// The visibility of the surface at 'position' (view space) with view-space 'normal', seen at the depth texel
// centre 'pixel', for the rotation 'noise' (a fraction of a half turn; the fixed 4x4 pattern).
// 'viewportSize' is the full resolution and 'halfSize' the AO texture's. The result is not clamped to 1 (see
// gtao_slice_visibility); the blur averages it over the 16 rotations of the pattern and clamps the mean.
float gtao_visibility(
  float2 pixel,
  float2 viewportSize,
  float2 halfSize,
  float3 position,
  float3 normal,
  float projectionScaleY,
  float radius,
  float thickness,
  float noise,
  bool orthographic
) {
    // The projection divides by clip.w, which stays one along parallel sight lines.
    float clipW = orthographic ? 1.0f : -position.z;
    float radiusPixels = gtao_radius_pixels(clipW, projectionScaleY, viewportSize.y, radius);
    if (radiusPixels < 1.0) {
        return 1.0;
    }
    // The radius is in half-resolution pixels along both axes; a step in full-resolution pixels per axis keeps
    // the same pixel distance on a target that is not square or not of even size.
    float2 pixelStep = radiusPixels / float(CONJURE_GTAO_STEPS) * viewportSize / halfSize;
    float falloffRadius = max(radius * (1.0 + thickness), 1e-4);
    float3 view = orthographic ? float3(0, 0, 1) : normalize(-position);
    float visibility = 0.0;
    CONJURE_GTAO_UNROLL
    for (int sliceIndex = 0; sliceIndex < CONJURE_GTAO_SLICES; ++sliceIndex) {
        float angle = (float(sliceIndex) / float(CONJURE_GTAO_SLICES) + noise) * CONJURE_PI;
        float2 direction = float2(cos(angle), sin(angle));
        gtao_slice slice = gtao_make_slice(normal, view, float3(direction.x, -direction.y, 0.0));
        float lowPositive = cos(slice.normalAngle + CONJURE_PI * 0.5);
        float lowNegative = cos(slice.normalAngle - CONJURE_PI * 0.5);
        float horizonPositive = gtao_horizon_cos(
          position, view, pixel, direction * pixelStep, viewportSize, falloffRadius, lowPositive
        );
        float horizonNegative = gtao_horizon_cos(
          position, view, pixel, -direction * pixelStep, viewportSize, falloffRadius, lowNegative
        );
        visibility += slice.weight * gtao_slice_visibility(slice, horizonPositive, horizonNegative);
    }
    return max(visibility / float(CONJURE_GTAO_SLICES), 0.0);
}

#endif // CONJURE_GTAO_HLSLI
