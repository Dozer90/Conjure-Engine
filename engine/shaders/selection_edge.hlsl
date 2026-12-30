// Compare groups before averaging coverage. Resolving the mask as colour would invent a third
// group where two instances touch. The sign is visibility, never a boundary within one group.
#include "gpu_types.hlsli"
#include "fullscreen.hlsli"
#include "colour.hlsli"
#include "volume_tint.hlsli"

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

// A positive sample count selects the contour above. With no mask samples the same display-space
// draw blends one volume over its projected bounds. t0 is then the view's resolved reverse-Z depth.
StructuredBuffer<float4> gVolumes : register(t2, space0);

float4 volume_tint(float2 uv) {
    uint base = gDrawFlags;
    float4 centre = gVolumes[base];
    float4 size = gVolumes[base + 1];
    float4 axisX = gVolumes[base + 2];
    float4 axisY = gVolumes[base + 3];
    float3x3 axes = float3x3(axisX.xyz, axisY.xyz, gVolumes[base + 4].xyz);
    float2 ndc = float2(2.0 * uv.x - 1.0, 1.0 - 2.0 * uv.y);
    float4 nearPoint = mul(float4(ndc, 1.0, 1.0), gView.worldFromClip);
    float4 farPoint = mul(float4(ndc, 0.0, 1.0), gView.worldFromClip);
    float3 start = nearPoint.xyz / nearPoint.w;
    float3 direction = normalize(farPoint.xyz - start * farPoint.w);
    float3 origin = mul(axes, start - centre.xyz);
    float3 ray = mul(axes, direction);

    float depth = 0.0;
    if (gDrawParam1 > 0.0) {
        depth = gSelection.Load(int3(uint2(uv * gView.viewportSize.xy), 0));
    }
    // A little past the whole shape. A ray through the centre would otherwise end on the far outline itself.
    float stop = 1.01 * (length(origin) + length(size.xyz) + centre.w + size.w);
    if (farPoint.w > 0.0) {
        stop = min(stop, length(farPoint.xyz / farPoint.w - start));
    }
    if (depth > 0.0) {
        // Keep coplanar walls and floors on the near side of the boundary.
        float4 hit = lerp(farPoint, nearPoint, depth);
        stop = max(0.0, dot(hit.xyz - start * hit.w, direction) * 0.997 / hit.w);
    }
    float crossings = axisY.w > 0.0 ?
      volume_crossings_flat(origin, ray, stop, size.xyz, centre.w, size.w) :
      volume_crossings(origin, ray, stop, size.xyz, centre.w, size.w);
    if (crossings <= 0.0) {
        discard;
    }
    float4 colour = unpack_rgba8(gDrawFirstInstance);
    float alpha = volume_opacity(crossings) * axisX.w * colour.a;
    return float4(srgb_to_linear(colour.rgb) * alpha, alpha);
}

float4 ps_main(fullscreen_output input) : SV_Target0 {
    [branch]
    if (gDrawParam0 == 0.0) {
        return volume_tint(input.uv);
    }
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
