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
    // Split-sum GGX with V = N, same parameterisation as the material BRDF lookup.
    for (uint i = 0; i < 16; ++i) {
        float phi = (2.0 * SKY_PI / 16.0) * float(i);
        float v = float(reversebits(i)) * 2.3283064365386963e-10;
        float cosTheta = sqrt((1.0 - v) / (1.0 + (alpha * alpha - 1.0) * v));
        float sinTheta = sqrt(max(0.0, 1.0 - cosTheta * cosTheta));
        float3 halfVector = normal * cosTheta + (tangent * cos(phi) + bitangent * sin(phi)) * sinTheta;
        float3 ray = 2.0 * cosTheta * halfVector - normal;
        float nDotL = saturate(dot(normal, ray));
        sum += nDotL * sky_radiance(ray);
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
