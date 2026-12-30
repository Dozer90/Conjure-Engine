// Draw the visible disc separately. Its light and shadow come from the extracted directional
// light, so the disc never enters the indirect lighting table.
#include "gpu_types.hlsli"
#include "fullscreen.hlsli"
#include "skylight.hlsli"

// Limit the visible source before atmospheric extinction so bloom stays close to
// the disc. The directional light on surfaces still receives the full illuminance.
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
    float edge = max(0.00001, 0.5 * fwidth(separation));
    float disc = 1.0 - smoothstep(radius - edge, radius + edge, separation);
    float height = sky_height(ray);
    float limb = max(0.0001, 0.5 * fwidth(height));
    disc *= smoothstep(-limb, limb, height);
    float projected = sin(gSky[0].w);
    float factor = min(1.0 / (SKY_PI * projected * projected), MAX_DISC_RADIANCE_PER_LUX);
    sky += gSky[2].rgb * (disc * factor);
    // Stable, approximately one display code of noise in dark gradients. Leave true black alone.
    float noise = frac(52.982 * frac(dot(input.position.xy, float2(0.06711, 0.00584)))) - 0.5;
    sky += noise * min(sky * 0.04, 0.007 * sqrt(sky));
    return float4(min(sky, 65504.0), 1.0);
}
