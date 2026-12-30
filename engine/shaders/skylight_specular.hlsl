// Render each roughness level directly from the continuous scattering table. No face
// borders to clamp to, readbacks or dependence on the previous face, mip or frame.
#include "skylight.hlsli"

CONJURE_IMAGE_FORMAT_RGBA16F
RWTexture2DArray<float4> gFaces : register(u0, space0);

// Same orientation as cubemap_texel_direction in environment_asset.cpp.
float3 sky_face(uint face, float2 st) {
    if (face == 0) { return float3(1.0, -st.y, -st.x); }
    if (face == 1) { return float3(-1.0, -st.y, st.x); }
    if (face == 2) { return float3(st.x, 1.0, st.y); }
    if (face == 3) { return float3(st.x, -1.0, -st.y); }
    if (face == 4) { return float3(st.x, -st.y, 1.0); }
    return float3(-st.x, -st.y, -1.0);
}

// Point samples stepping across the ground together leave a series of false horizons.
// Split a crossing footprint at the tangent, sampling each part at its midpoint.
float3 sky_footprint(float3 ray, float radius) {
    float angle = sky_scattering_angle(ray);
    float h = sky_height_above_horizon(ray);
    [branch]
    if (abs(h) >= radius) {
        return sky_table_radiance(angle, h);
    }
    float3 ground = sky_table_radiance(angle, 0.5 * (h - radius));
    float3 air = sky_table_radiance(angle, 0.5 * (h + radius));
    return lerp(ground, air, smoothstep(-radius, radius, h));
}

float3 sky_reflection(float3 normal, float roughness) {
    if (roughness <= 0.0) {
        return sky_radiance(normal);
    }
    float alpha = roughness * roughness;
    float3 up = abs(normal.y) < 0.999 ? float3(0, 1, 0) : float3(1, 0, 0);
    float3 tangent = normalize(cross(up, normal));
    float3 bitangent = cross(normal, tangent);
    float3 sum = 0.0;
    float weight = 0.0;
    // Split-sum GGX with V = N. Only v below 1 / (1 + alpha^2) reflects above the surface.
    // Spiral through equal probability intervals without putting a tap on the central ray.
    const uint SAMPLES = 32;
    float interval = 1.0 / (float(SAMPLES) * (1.0 + alpha * alpha));
    float pole = max(0.0, 0.5 * SKY_PI - abs(gSky[4].w + sky_edge()));
    [loop]
    for (uint i = 0; i < SAMPLES; ++i) {
        float phi = 2.39996323 * float(i);
        float v = (float(i) + 0.5) * interval;
        float denominator = 1.0 + (alpha * alpha - 1.0) * v;
        float cosTheta = sqrt((1.0 - v) / denominator);
        float sinTheta = sqrt(max(0.0, 1.0 - cosTheta * cosTheta));
        float3 halfVector = normal * cosTheta + (tangent * cos(phi) + bitangent * sin(phi)) * sinTheta;
        float3 ray = 2.0 * cosTheta * halfVector - normal;
        float nDotL = saturate(dot(normal, ray));
        // Match a disc of area pi*r^2 to the solid angle of the interval:
        // 2*pi * |d(N.L)/dv| * interval. Stop at the pole if the horizon is shifted.
        float radius = min(pole, 2.0 * alpha * sqrt(interval) / denominator);
        sum += nDotL * sky_footprint(ray, radius);
        weight += nDotL;
    }
    return sum / max(weight, 0.0001);
}

[numthreads(8, 8, 1)]
void cs_main(uint3 id : SV_DispatchThreadID) {
    uint width;
    uint height;
    uint layers;
    gFaces.GetDimensions(width, height, layers);
    if (id.x >= width || id.y >= height || id.z >= layers) {
        return;
    }
    float2 st = (float2(id.xy) + 0.5) * 2.0 / float2(width, height) - 1.0;
    float3 normal = normalize(sky_face(id.z, st));
    float roughness = log2(gSky[2].w / float(width)) / gSky[5].w;
    gFaces[id] = float4(min(sky_reflection(normal, roughness), 65504.0), 1.0);
}
