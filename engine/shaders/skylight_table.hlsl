// The moving sun samples two stationary tables. Integrate radiance once for each
// scattering angle and elevation, shared by all cameras, reflections and diffuse light.
#include "skylight_air.hlsli"

Texture2D<float4> gMultiple : register(t1, space0);
SamplerState gSkySampler : register(s0, space0);
CONJURE_IMAGE_FORMAT_RGBA16F
RWTexture2D<float4> gDestination : register(u0, space0);

float3 multiple_light(float h, float solar) {
    float2 uv = saturate(float2(solar * 0.5 + 0.5, sqrt(h / AIR_TOP)));
    return gMultiple.SampleLevel(gSkySampler, (uv * 31.0 + 0.5) / 32.0, 0.0).rgb;
}

float3 atmosphere(float cosine, float elevation) {
    float mu = sin(clamp(elevation, -0.5 * SKY_PI, 0.5 * SKY_PI));
    float solar = sin(clamp(gSky[1].w, -0.5 * SKY_PI, 0.5 * SKY_PI));
    float radius = gSky[3].w;
    float phase = 1.0 + cosine * cosine;
    float rayleigh = 3.0 * phase / (16.0 * SKY_PI);
    const float G = 0.8;
    float lobe = max(1.0 + G * G - 2.0 * G * cosine, 0.0001);
    float haze = 3.0 * (1.0 - G * G) * phase / (8.0 * SKY_PI * (2.0 + G * G) * lobe * sqrt(lobe));

    bool ground;
    float distanceKm = path_length(SKY_EYE, mu, ground);
    float3 radiance = 0.0;
    float3 remaining = 1.0;
    float previous = 0.0;
    [loop]
    for (uint i = 1; i <= 24; ++i) {
        float fraction = float(i) / 24.0;
        float endKm = distanceKm * (fraction * fraction);
        float ds = endKm - previous;
        float s = previous + 0.4 * ds;
        previous = endKm;
        float h = altitude_at(SKY_EYE, mu, s);
        float sun = ((radius + SKY_EYE) * solar + s * cosine) / (radius + h);
        medium air = layers(h);
        float3 transmitted = exp(-air.extinction * ds);
        float3 direct = (air.rayleigh * rayleigh + air.haze * haze) * beam(h, sun);
        float3 indirect = (air.rayleigh + air.haze) * multiple_light(h, sun);
        radiance += remaining * (direct + indirect) * (1.0 - transmitted) / max(air.extinction, 1e-9);
        remaining *= transmitted;
    }

    float3 sky = radiance * gSky[1].rgb;
    // Whole by 4.5 degrees below the horizon, so the sky never gets darker at dusk than it is at night.
    float3 night = gSky[5].rgb * (1.0 - smoothstep(-0.07854, 0.035, gSky[1].w));
    if (ground) {
        // Use the ground-level beam already integrated for the directional light.
        float coverage = saturate((solar - tangent_cosine(0.001)) / SUN_PENUMBRA + 0.5);
        float3 direct = gSky[2].rgb * (coverage * max(0.0, solar) / SKY_PI);
        float3 indirect = gSky[1].rgb * multiple_light(0.001, solar);
        return sky + gSky[4].rgb * (remaining * (direct + indirect) + night);
    }
    return sky + night * (1.4 - 0.8 * smoothstep(-0.02, 0.65, elevation));
}

[numthreads(8, 8, 1)]
void cs_main(uint3 id : SV_DispatchThreadID) {
    uint width;
    uint height;
    gDestination.GetDimensions(width, height);
    float angle = SKY_PI * float(id.x) / float(width - 1);
    float y = (float(id.y) + 0.5) * (2.0 / float(height)) - 1.0;
    float3 radiance = atmosphere(cos(angle), sky_edge() + y * y * y * SKY_PI);
    gDestination[id.xy] = float4(clamp(radiance, 0.0, 65504.0), 1.0);
}
