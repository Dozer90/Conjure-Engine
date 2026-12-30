// Based on Sébastien Hillaire, "A Scalable and Production Ready Sky and Atmosphere
// Rendering Technique" (2020). Distances are in kilometres. The planet's surface is
// altitude zero. A direction's vertical cosine is measured against the local normal.
#ifndef CONJURE_SKYLIGHT_AIR_HLSLI
#define CONJURE_SKYLIGHT_AIR_HLSLI

#define CONJURE_BUILD_SKY_TABLE
#include "skylight.hlsli"

static const float AIR_TOP = 100.0;
static const float SUN_PENUMBRA = 0.0093;

struct medium {
    float3 rayleigh;
    float haze;
    float3 extinction;
};

medium layers(float h) {
    medium result;
    result.rayleigh = float3(0.005802, 0.013558, 0.033100) * (gSky[3].x * exp(-h / 8.0));
    float dust = gSky[3].y * exp(-h / 1.2);
    result.haze = 0.003996 * dust;
    float ozone = gSky[3].z * saturate(1.0 - abs(h - 25.0) / 15.0);
    result.extinction = result.rayleigh + 0.004400 * dust + float3(0.000650, 0.001881, 0.000085) * ozone;
    return result;
}

// Factor differences of squares and use the conjugate root when the subtraction would
// cancel. At the maximum radius even the camera's 50 metres can disappear in R + h.
float altitude_at(float h, float mu, float distanceKm) {
    float radius = gSky[3].w;
    float delta = h * (2.0 * radius + h) + distanceKm * (distanceKm + 2.0 * (radius + h) * mu);
    delta = max(delta, 0.0);
    return delta / (sqrt(radius * radius + delta) + radius);
}

float through_air(float h, float mu) {
    float radius = gSky[3].w;
    float along = (radius + h) * mu;
    float shell = max(0.0, AIR_TOP - h) * (2.0 * radius + AIR_TOP + h);
    float root = sqrt(along * along + shell);
    return along > 0.0 ? shell / max(root + along, 1e-10) : root - along;
}

float path_length(float h, float mu, out bool hitGround) {
    float radius = gSky[3].w;
    float along = (radius + h) * mu;
    float shell = h * (2.0 * radius + h);
    float discriminant = along * along - shell;
    hitGround = mu < 0.0 && discriminant > 0.0;
    if (hitGround) {
        return shell / (sqrt(discriminant) - along);
    }
    return through_air(h, mu);
}

float tangent_cosine(float h) {
    float radius = gSky[3].w;
    return -sqrt(h * (2.0 * radius + h)) / (radius + h);
}

float3 transmission(float h, float mu) {
    float ds = through_air(h, mu) / 12.0;
    float3 depth = 0.0;
    [loop]
    for (uint i = 0; i < 12; ++i) {
        depth += layers(altitude_at(h, mu, (float(i) + 0.5) * ds)).extinction;
    }
    return exp(-ds * depth);
}

#ifndef CONJURE_BUILD_TRANSMISSION
Texture2D<float4> gTransmission : register(t0, space0);

// Keep the ground shadow analytic. Store only the light through the air, concentrating
// samples near the tangent and the dense bottom of the atmosphere.
float3 beam(float h, float mu) {
    mu = clamp(mu, -1.0, 1.0);
    float tangent = tangent_cosine(h);
    float coverage = saturate((mu - tangent) / SUN_PENUMBRA + 0.5);
    if (coverage == 0.0) {
        return 0.0;
    }
    float low = max(-1.0, tangent - 0.5 * SUN_PENUMBRA);
    float2 uv = sqrt(saturate(float2((mu - low) / (1.0 - low), h / AIR_TOP)));
    uint width;
    uint height;
    gTransmission.GetDimensions(width, height);
    float2 texel = uv * float2(width - 1, height - 1);
    int2 cell = int2(min(uint2(texel), uint2(width - 2, height - 2)));
    float3 a = gTransmission.Load(int3(cell, 0)).rgb;
    float3 b = gTransmission.Load(int3(cell + int2(1, 0), 0)).rgb;
    float3 c = gTransmission.Load(int3(cell + int2(0, 1), 0)).rgb;
    float3 d = gTransmission.Load(int3(cell + int2(1, 1), 0)).rgb;
    float2 f = texel - float2(cell);
    float3 mean = lerp(lerp(a, b, f.x), lerp(c, d, f.x), f.y);
    // A grazing ray can cross a whole layer within one cell on a large planet. Refine
    // where the texels disagree by 1 to 2 percentage points RMS. Interpolating the
    // second moment keeps the decision continuous across cell boundaries.
    float3 moment = lerp(lerp(a * a, b * b, f.x), lerp(c * c, d * d, f.x), f.y);
    float3 variance = moment - mean * mean;
    float refine = smoothstep(0.0001, 0.0004, max(variance.r, max(variance.g, variance.b)));
    [branch]
    if (refine > 0.0) {
        mean = lerp(mean, transmission(h, mu), refine);
    }
    return coverage * mean;
}
#endif
#endif
