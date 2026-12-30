// Draw the visible disc separately. Its light and shadow come from the extracted directional
// light, so the disc never enters the indirect lighting table.
#include "gpu_types.hlsli"
#include "fullscreen.hlsli"
#include "skylight.hlsli"

// At the horizon the noon limit drives even the green of a red beam into the
// shoulder of the tone curve. Open the limit in stops from unity to the usual
// bloom cap at the 40 degree white point. Only scale the transmitted disc.
static const float MAX_DISC_RADIANCE_PER_LUX = 64.0;

fullscreen_output vs_main(uint vertexId : SV_VertexID) {
    return fullscreen_vs(vertexId);
}

float4 ps_main(fullscreen_output input) : SV_Target0 {
    float2 ndc = float2(input.uv.x * 2.0 - 1.0, 1.0 - input.uv.y * 2.0);
    float4 farPoint = mul(float4(ndc, 0.0, 1.0), gView.worldFromClip);
    float4 nearPoint = mul(float4(ndc, 1.0, 1.0), gView.worldFromClip);
    float3 ray = normalize(farPoint.xyz - nearPoint.xyz * (farPoint.w / nearPoint.w));
    float3 sky = sky_radiance(ray);
    float radius = 2.0 * sin(0.5 * gSky[0].w);
    float separation = length(ray - gSky[0].xyz);
    // Measure a pixel in the same chord units as the disc. The derivative of separation
    // alone can vanish across the middle of a small sun and leave a hard stair step.
    float pixel = max(length(ddx(ray)), length(ddy(ray)));
    float edge = max(0.00001, 0.75 * pixel);
    float disc = 1.0 - smoothstep(radius - edge, radius + edge, separation);
    float height = sky_height_above_horizon(ray);
    float limb = max(0.00001, 0.5 * fwidth(height));
    disc *= smoothstep(-limb, limb, height);
    float projected = sin(gSky[0].w);
    float rise = smoothstep(0.0, radians(40.0), gSky[1].w);
    float limit = exp2(log2(MAX_DISC_RADIANCE_PER_LUX) * rise);
    float factor = min(1.0 / (SKY_PI * projected * projected), limit);
    sky += gSky[2].rgb * (disc * factor);
    float glow = gView.environmentParams.w;
    if (glow > 0.0) {
        // The halo fades with the square of the distance, so a stronger one also reaches further instead of
        // growing a hard edge. It ends a quarter turn from the sun. Chord distances keep even a tiny sun soft.
        float ratio = separation / max(0.02, 3.0 * radius);
        float halo = 0.2 / (1.0 + ratio * ratio) * saturate(1.0 - 0.5 * separation * separation);
        float intensity = glow * halo * smoothstep(-limb, limb, height);
        sky += min(gSky[2].rgb, 65504.0) * intensity;
    }
    // Stable, approximately one display code of noise in dark gradients. Leave true black alone.
    float noise = frac(52.982 * frac(dot(input.position.xy, float2(0.06711, 0.00584)))) - 0.5;
    sky += noise * min(sky * 0.04, 0.007 * sqrt(sky));
    return float4(min(sky, 65504.0), 1.0);
}
