// Hillaire's isotropic multiple scattering approximation. One group per altitude
// and solar elevation. The 64 lanes integrate directions on a Fibonacci sphere.
#include "skylight_air.hlsli"

CONJURE_IMAGE_FORMAT_RGBA16F
RWTexture2D<float4> gDestination : register(u0, space0);
groupshared float3 sLight[64];
groupshared float3 sReturn[64];

[numthreads(64, 1, 1)]
void cs_main(uint3 id : SV_GroupID, uint lane : SV_GroupIndex) {
    float2 uv = float2(id.xy) / 31.0;
    float h = 0.001 + 99.9 * uv.y * uv.y;
    float solar = 2.0 * uv.x - 1.0;
    float radius = gSky[3].w;
    float i = float(lane) + 0.5;
    float mu = 1.0 - i / 32.0;
    float x = sqrt(1.0 - mu * mu) * cos(i * 2.39996323);
    float cosine = mu * solar + x * sqrt(max(0.0, 1.0 - solar * solar));

    bool ground;
    float distanceKm = path_length(h, mu, ground);
    float ds = distanceKm / 20.0;
    float3 remaining = 1.0;
    float3 radiance = 0.0;
    float3 returned = 0.0;
    [loop]
    for (uint j = 0; j < 20; ++j) {
        float s = (float(j) + 0.5) * ds;
        float altitude = altitude_at(h, mu, s);
        float sun = ((radius + h) * solar + s * cosine) / (radius + altitude);
        medium air = layers(altitude);
        float3 transmitted = exp(-air.extinction * ds);
        float3 integral = remaining * (1.0 - transmitted) / max(air.extinction, 1e-9);
        float3 scattered = integral * (air.rayleigh + air.haze);
        radiance += scattered * beam(altitude, sun) / (4.0 * SKY_PI);
        returned += scattered;
        remaining *= transmitted;
    }
    if (ground) {
        float sun = ((radius + h) * solar + distanceKm * cosine) / radius;
        radiance += remaining * (gSky[4].rgb / SKY_PI) * max(0.0, sun) * beam(0.001, sun);
    }

    sLight[lane] = radiance;
    sReturn[lane] = returned;
    GroupMemoryBarrierWithGroupSync();
    [unroll]
    for (uint stride = 32; stride != 0; stride >>= 1) {
        if (lane < stride) {
            sLight[lane] += sLight[lane + stride];
            sReturn[lane] += sReturn[lane + stride];
        }
        GroupMemoryBarrierWithGroupSync();
    }
    if (lane == 0) {
        // Mean incoming radiance times the geometric series 1 / (1 - mean return).
        float3 result = sLight[0] / max(64.0 - sReturn[0], 1e-5);
        gDestination[id.xy] = float4(clamp(result, 0.0, 65504.0), 1.0);
    }
}
