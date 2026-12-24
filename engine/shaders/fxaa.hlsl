// FXAA (anti-aliasing design 2.2 decision 6, 2.4): one fullscreen pass after tonemap that softens the
// stair-steps of every kind of edge, written in this repository from the published description of
// Lottes' algorithm (no third-party code). Per pixel:
//
// 1. Luma of the centre and its eight neighbours, read with Load and clamped to the viewport. Luma is
//    perceptual, sqrt(dot(linear, (0.299, 0.587, 0.114))): the source is RGBA8_SRGB, so the hardware
//    hands the shader linear colour and the square root brings the contrast tests close to what the eye
//    sees.
// 2. Early out: when the contrast of the centre and its four direct neighbours is below
//    max(0.0312, lumaMax * 0.125) the centre is returned unchanged, so flat regions stay bit-exact.
// 3. Sub-pixel offset: how far the centre stands out from the weighted 3x3 average, shaped by a
//    smoothstep, squared and scaled by gView.antiAliasingParams.y (the FXAA sub-pixel amount).
// 4. Edge direction (horizontal or vertical) from the second differences of the 3x3 luma, and the side
//    with the steeper gradient.
// 5. A 12-step search along the edge in both directions (steps 1, 1, 1, 1, 1, 1.5, 2, 2, 2, 2, 4, 8
//    pixels) through bilinear SampleLevel on the line between the two pixels, until the luma leaves the
//    edge's local average by a quarter of the gradient.
// 6. Edge offset from the nearer end; the final offset is the larger of the edge and sub-pixel offsets,
//    and the colour is one bilinear sample shifted across the edge by it. That blend is done in linear
//    space by the sampler, the physically correct coverage blend, and needs no UNORM view of the sRGB
//    texture.
//
// Every tap, Load or sample, is clamped to gView.viewportRect (x0, y0, x1, y1 in ldr_scene, x1 / y1
// exclusive) with bilinear positions kept half a texel inside it. ldr_scene has the view's size, so a
// split-screen view never reads its neighbour. A pixel outside the rectangle (or an empty rectangle) is
// returned unchanged. The output alpha is always the centre's alpha: LDR alpha reaches the editor viewport
// image and read-backs.
//
// Bindings (fullscreen layout): t0 = ldr_scene (RGBA8_SRGB), s0 = linear clamp sampler.

#include "gpu_types.hlsli"
#include "fullscreen.hlsli"

Texture2D gLdrScene : register(t0, space0);
SamplerState gLinearClampSampler : register(s0, space0);

#define CONJURE_FXAA_EDGE_THRESHOLD 0.125
#define CONJURE_FXAA_EDGE_THRESHOLD_MIN 0.0312
#define CONJURE_FXAA_SEARCH_STEPS 12

static const float CONJURE_FXAA_STEP_LENGTHS[CONJURE_FXAA_SEARCH_STEPS] = {
    1.0, 1.0, 1.0, 1.0, 1.0, 1.5, 2.0, 2.0, 2.0, 2.0, 4.0, 8.0
};

// The pixel rectangle the pass may read: the view's viewport inside the texture, both bounds inclusive.
struct fxaa_bounds {
    int2 low;
    int2 high;
    float2 textureSize;
};

float fxaa_luma(float3 linearColour) {
    return sqrt(max(dot(linearColour, float3(0.299, 0.587, 0.114)), 0.0));
}

float fxaa_load_luma(fxaa_bounds bounds, int2 pixel) {
    int2 clamped = clamp(pixel, bounds.low, bounds.high);
    return fxaa_luma(gLdrScene.Load(int3(clamped, 0)).rgb);
}

// A position in pixels (texel centres at +0.5) kept half a texel inside the bounds, so a bilinear tap
// there weighs no texel outside them.
float2 fxaa_clamp_position(fxaa_bounds bounds, float2 position) {
    return clamp(position, float2(bounds.low) + 0.5, float2(bounds.high) + 0.5);
}

float3 fxaa_sample(fxaa_bounds bounds, float2 position) {
    float2 uv = fxaa_clamp_position(bounds, position) / bounds.textureSize;
    return gLdrScene.SampleLevel(gLinearClampSampler, uv, 0.0).rgb;
}

fullscreen_output vs_main(uint vertexId : SV_VertexID) {
    return fullscreen_vs(vertexId);
}

float4 ps_main(fullscreen_output input) : SV_Target0 {
    int2 pixel = int2(input.position.xy);
    float4 centre = gLdrScene.Load(int3(pixel, 0));

    uint width;
    uint height;
    gLdrScene.GetDimensions(width, height);
    fxaa_bounds bounds;
    bounds.low = max(int2(gView.viewportRect.xy), int2(0, 0));
    bounds.high = min(int2(gView.viewportRect.zw) - 1, int2(width, height) - 1);
    bounds.textureSize = float2(max(width, 1), max(height, 1));
    if (any(bounds.high < bounds.low) || any(pixel < bounds.low) || any(pixel > bounds.high)) {
        return centre;
    }

    float lumaCentre = fxaa_luma(centre.rgb);
    float lumaNorth = fxaa_load_luma(bounds, pixel + int2(0, -1));
    float lumaSouth = fxaa_load_luma(bounds, pixel + int2(0, 1));
    float lumaWest = fxaa_load_luma(bounds, pixel + int2(-1, 0));
    float lumaEast = fxaa_load_luma(bounds, pixel + int2(1, 0));
    float lumaMax = max(lumaCentre, max(max(lumaNorth, lumaSouth), max(lumaWest, lumaEast)));
    float lumaMin = min(lumaCentre, min(min(lumaNorth, lumaSouth), min(lumaWest, lumaEast)));
    float lumaRange = lumaMax - lumaMin;
    if (lumaRange < max(CONJURE_FXAA_EDGE_THRESHOLD_MIN, lumaMax * CONJURE_FXAA_EDGE_THRESHOLD)) {
        return centre;
    }

    float lumaNorthWest = fxaa_load_luma(bounds, pixel + int2(-1, -1));
    float lumaNorthEast = fxaa_load_luma(bounds, pixel + int2(1, -1));
    float lumaSouthWest = fxaa_load_luma(bounds, pixel + int2(-1, 1));
    float lumaSouthEast = fxaa_load_luma(bounds, pixel + int2(1, 1));

    // Sub-pixel aliasing: the centre against the weighted average of its neighbourhood.
    float lumaAverage = (2.0 * (lumaNorth + lumaSouth + lumaWest + lumaEast) + lumaNorthWest + lumaNorthEast
      + lumaSouthWest + lumaSouthEast) / 12.0;
    float subpixelContrast = saturate(abs(lumaAverage - lumaCentre) / lumaRange);
    float subpixelShape = (3.0 - 2.0 * subpixelContrast) * subpixelContrast * subpixelContrast;
    float subpixelOffset = subpixelShape * subpixelShape * saturate(gView.antiAliasingParams.y);

    // A horizontal edge changes along y: its vertical second differences dominate.
    float edgeHorizontal = 2.0 * abs(lumaNorth + lumaSouth - 2.0 * lumaCentre)
      + abs(lumaNorthWest + lumaSouthWest - 2.0 * lumaWest) + abs(lumaNorthEast + lumaSouthEast - 2.0 * lumaEast);
    float edgeVertical = 2.0 * abs(lumaWest + lumaEast - 2.0 * lumaCentre)
      + abs(lumaNorthWest + lumaNorthEast - 2.0 * lumaNorth) + abs(lumaSouthWest + lumaSouthEast - 2.0 * lumaSouth);
    bool horizontal = edgeHorizontal >= edgeVertical;

    // The two pixels across the edge, and the side with the steeper gradient.
    float lumaNegative = horizontal ? lumaNorth : lumaWest;
    float lumaPositive = horizontal ? lumaSouth : lumaEast;
    float gradientNegative = lumaNegative - lumaCentre;
    float gradientPositive = lumaPositive - lumaCentre;
    bool negativeSteepest = abs(gradientNegative) >= abs(gradientPositive);
    float gradientScaled = 0.25 * max(abs(gradientNegative), abs(gradientPositive));
    float acrossStep = negativeSteepest ? -1.0 : 1.0;
    float lumaLocalAverage = 0.5 * (lumaCentre + (negativeSteepest ? lumaNegative : lumaPositive));

    float2 acrossAxis = horizontal ? float2(0.0, 1.0) : float2(1.0, 0.0);
    float2 alongAxis = horizontal ? float2(1.0, 0.0) : float2(0.0, 1.0);
    float2 centrePosition = float2(pixel) + 0.5;
    float2 edgePosition = fxaa_clamp_position(bounds, centrePosition + acrossAxis * (0.5 * acrossStep));

    // The end search, both directions at once along the line between the two pixels. The positions are
    // not clamped, only the taps (fxaa_sample): a search that runs past the viewport keeps reading its
    // border pixels, like a clamp sampler at the texture edge, so an edge that meets the border is
    // measured to its real end instead of to a distance of 0 at the border.
    float firstStep = CONJURE_FXAA_STEP_LENGTHS[0];
    float2 positionBackward = edgePosition - alongAxis * firstStep;
    float2 positionForward = edgePosition + alongAxis * firstStep;
    float lumaEndBackward = fxaa_luma(fxaa_sample(bounds, positionBackward)) - lumaLocalAverage;
    float lumaEndForward = fxaa_luma(fxaa_sample(bounds, positionForward)) - lumaLocalAverage;
    bool reachedBackward = abs(lumaEndBackward) >= gradientScaled;
    bool reachedForward = abs(lumaEndForward) >= gradientScaled;
    for (int stepIndex = 1; stepIndex < CONJURE_FXAA_SEARCH_STEPS; ++stepIndex) {
        if (reachedBackward && reachedForward) {
            break;
        }
        float stepLength = CONJURE_FXAA_STEP_LENGTHS[stepIndex];
        if (!reachedBackward) {
            positionBackward -= alongAxis * stepLength;
            lumaEndBackward = fxaa_luma(fxaa_sample(bounds, positionBackward)) - lumaLocalAverage;
            reachedBackward = abs(lumaEndBackward) >= gradientScaled;
        }
        if (!reachedForward) {
            positionForward += alongAxis * stepLength;
            lumaEndForward = fxaa_luma(fxaa_sample(bounds, positionForward)) - lumaLocalAverage;
            reachedForward = abs(lumaEndForward) >= gradientScaled;
        }
    }

    // The nearer end decides the offset. It applies only when the luma at that end lies on the other side
    // of the local average from the centre's luma; otherwise the stair-step that ends there is not the
    // centre's and the centre keeps its place on the edge.
    float distanceBackward = dot(centrePosition - positionBackward, alongAxis);
    float distanceForward = dot(positionForward - centrePosition, alongAxis);
    bool backwardNearer = distanceBackward < distanceForward;
    float distanceNearest = min(distanceBackward, distanceForward);
    float edgeLength = max(distanceBackward + distanceForward, 1e-4);
    float lumaEndNearest = backwardNearer ? lumaEndBackward : lumaEndForward;
    bool centreBelowAverage = lumaCentre < lumaLocalAverage;
    bool endOpposesCentre = (lumaEndNearest < 0.0) != centreBelowAverage;
    float edgeOffset = endOpposesCentre ? 0.5 - distanceNearest / edgeLength : 0.0;

    float finalOffset = max(edgeOffset, subpixelOffset);
    float3 colour = fxaa_sample(bounds, centrePosition + acrossAxis * (finalOffset * acrossStep));
    return float4(colour, centre.a);
}
