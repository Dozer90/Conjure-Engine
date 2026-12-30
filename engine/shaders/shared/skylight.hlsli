#ifndef CONJURE_SKYLIGHT_HLSLI
#define CONJURE_SKYLIGHT_HLSLI

#include "common.hlsli"

// One shared frame of linear radiance. skylight_resources::update packs the sun direction and
// angular radius, daylight and altitude, transmitted sunlight, atmosphere, ground and night.
StructuredBuffer<float4> gSky : register(t2, space0);
static const float SKY_PI = 3.14159265359;

// Concentrate samples about the shifted horizon. Using scattering angle rather than longitude
// keeps the table periodic without a seam or an arbitrary bearing when the sun passes overhead.
float sky_height(float3 ray) {
    return asin(clamp(ray.y, -1.0, 1.0)) - gSky[4].w;
}

#ifndef CONJURE_BUILD_SKY_TABLE
Texture2D<float4> gAtmosphere : register(t0, space0);
SamplerState gSkySampler : register(s0, space0);

float3 sky_radiance(float3 ray) {
    float h = sky_height(ray);
    float angle = acos(clamp(dot(ray, gSky[0].xyz), -1.0, 1.0));
    float2 uv = float2(angle / SKY_PI, 0.5 + 0.5 * sign(h) * sqrt(abs(h) / SKY_PI));
    return gAtmosphere.SampleLevel(gSkySampler, uv, 0.0).rgb;
}
#endif
#endif
