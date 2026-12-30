#ifndef CONJURE_SKYLIGHT_HLSLI
#define CONJURE_SKYLIGHT_HLSLI

#include "common.hlsli"

// One shared frame of linear radiance. skylight_resources::update packs the sun direction and
// angular radius, daylight and altitude, transmitted sunlight, atmosphere, ground and night.
StructuredBuffer<float4> gSky : register(t2, space0);
static const float SKY_PI = 3.14159265359;
static const float SKY_EYE = 0.05;   // kilometres above the surface

// The geometric horizon is slightly below horizontal. Put the tangent exactly between
// two rows, even when the planet is small enough to make the dip appreciable.
float sky_edge() {
    float radius = gSky[3].w;
    return -asin(sqrt(SKY_EYE * (2.0 * radius + SKY_EYE)) / (radius + SKY_EYE));
}

// Concentrate samples about the shifted horizon. Using scattering angle rather than longitude
// keeps the table periodic without a seam or an arbitrary bearing when the sun passes overhead.
float sky_height(float3 ray) {
    return asin(clamp(ray.y, -1.0, 1.0)) - gSky[4].w;
}

#ifndef CONJURE_BUILD_SKY_TABLE
Texture2D<float4> gAtmosphere : register(t0, space0);
SamplerState gSkySampler : register(s0, space0);

float3 sky_radiance(float3 ray) {
    uint width;
    uint height;
    gAtmosphere.GetDimensions(width, height);
    float h = sky_height(ray) - sky_edge();
    float angle = acos(clamp(dot(ray, gSky[0].xyz), -1.0, 1.0));
    // Invert the cubic elevation spacing. Never interpolate from air into the ground.
    float y = max(pow(abs(h) / SKY_PI, 1.0 / 3.0), 1.0 / float(height));
    float u = (angle / SKY_PI * float(width - 1) + 0.5) / float(width);
    float2 uv = float2(u, 0.5 + (h < 0.0 ? -0.5 : 0.5) * y);
    return gAtmosphere.SampleLevel(gSkySampler, uv, 0.0).rgb;
}
#endif
#endif
