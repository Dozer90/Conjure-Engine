// Compare groups before averaging coverage. Resolving the mask as colour would invent a third
// group where two instances touch. The sign is visibility, never a boundary within one group.
#include "gpu_types.hlsli"
#include "fullscreen.hlsli"
#include "colour.hlsli"

Texture2D<float> gSelection : register(t0, space0);
SamplerState gSelectionClamp : register(s1, space0);

fullscreen_output vs_main(uint vertexId : SV_VertexID) {
    return fullscreen_vs(vertexId);
}

float4 selection_samples(float2 uv) {
    if (gDrawParam0 == 1.0) {
        return gSelection.SampleLevel(gSelectionClamp, uv, 0.0).xxxx;
    }
    // A display-pixel centre lies between its four subpixels. Gather returns the same four
    // lanes in the same order at each integral offset, even across view or target resizes.
    return gSelection.GatherRed(gSelectionClamp, uv);
}

float4 boundary(float4 centre, float4 neighbour, inout float4 visible) {
    visible = max(visible, neighbour);
    return saturate(abs(abs(centre) - abs(neighbour)));
}

float4 contour(float2 uv, float2 texel, float4 centre, float radius, inout float4 visible) {
    // The eight offsets approximate a disc. Axial offsets give the exact requested stroke on
    // a straight edge. Shorter diagonals keep a diagonal edge from growing by sqrt(2).
    float2 x = float2(radius * texel.x, 0.0);
    float2 y = float2(0.0, radius * texel.y);
    float2 diagonal = round(radius * 0.70710678) * texel;
    float4 edge = boundary(centre, selection_samples(uv + x), visible);
    edge = max(edge, boundary(centre, selection_samples(uv - x), visible));
    edge = max(edge, boundary(centre, selection_samples(uv + y), visible));
    edge = max(edge, boundary(centre, selection_samples(uv - y), visible));
    edge = max(edge, boundary(centre, selection_samples(uv + diagonal), visible));
    edge = max(edge, boundary(centre, selection_samples(uv - diagonal), visible));
    diagonal.x = -diagonal.x;
    edge = max(edge, boundary(centre, selection_samples(uv + diagonal), visible));
    edge = max(edge, boundary(centre, selection_samples(uv - diagonal), visible));
    return edge;
}

float4 ps_main(fullscreen_output input) : SV_Target0 {
    float2 pixel = gView.viewportSize.zw;
    float2 uv = (floor(input.uv * gView.viewportSize.xy) + 0.5) * pixel;
    float2 texel = pixel / gDrawParam0;
    float4 centre = selection_samples(uv);
    float4 visible = centre;
    // Interpolate coverage, never the group identifiers, at fractional editor scales such as 125%.
    float radius = gDrawParam1 * gDrawParam0 * 0.5;
    float4 edge = contour(uv, texel, centre, floor(radius), visible);
    [branch]
    if (frac(radius) > 0.0) {
        float4 outer = contour(uv, texel, centre, ceil(radius), visible);
        edge = lerp(edge, outer, frac(radius));
    }
    if (!any(edge)) {
        discard;
    }

    // The outside of the stroke is darker to stay readable against light scenery.
    // On the interior side the selected surface itself decides visibility. Outside it use
    // the nearest visible neighbour, with hidden-only edges at reduced opacity.
    float4 solid = step(0.5, abs(centre));
    float4 shade = lerp(0.38, 1.0, solid);
    float4 opacity = lerp(0.35, 1.0, step(0.5, lerp(visible, centre, solid)));
    float4 coverage = edge * opacity;
    float4 colour = unpack_rgba8(gDrawFirstInstance);
    float alpha = dot(coverage, float4(0.25, 0.25, 0.25, 0.25)) * colour.a;
    float intensity = dot(coverage, shade) * 0.25 * colour.a;
    return float4(srgb_to_linear(colour.rgb) * intensity, alpha);
}
