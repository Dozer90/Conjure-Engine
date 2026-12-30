// Project 256 equal-area samples onto the same real SH basis as the imported environments.
// forward_pbr applies the cosine convolution. Store exactly its seven packed float4s.
#include "skylight.hlsli"

RWStructuredBuffer<float4> gCoefficients : register(u0, space0);
groupshared float3 sProjection[9][64];

[numthreads(64, 1, 1)]
void cs_main(uint lane : SV_GroupIndex) {
    float3 sums[9];
    [unroll]
    for (uint k = 0; k < 9; ++k) {
        sums[k] = 0.0;
    }
    for (uint i = lane; i < 256; i += 64) {
        // A fixed spherical Fibonacci lattice gives the same answer in all views and frames.
        float y = 1.0 - (float(i) + 0.5) / 128.0;
        float radius = sqrt(max(0.0, 1.0 - y * y));
        float angle = float(i) * 2.39996323;
        float x = radius * cos(angle);
        float z = radius * sin(angle);
        float3 radiance = sky_radiance(float3(x, y, z)) * (4.0 * SKY_PI / 256.0);
        sums[0] += radiance * 0.282095;
        sums[1] += radiance * (0.488603 * y);
        sums[2] += radiance * (0.488603 * z);
        sums[3] += radiance * (0.488603 * x);
        sums[4] += radiance * (1.092548 * x * y);
        sums[5] += radiance * (1.092548 * y * z);
        sums[6] += radiance * (0.315392 * (3.0 * z * z - 1.0));
        sums[7] += radiance * (1.092548 * x * z);
        sums[8] += radiance * (0.546274 * (x * x - y * y));
    }
    [unroll]
    for (uint j = 0; j < 9; ++j) {
        sProjection[j][lane] = sums[j];
    }
    GroupMemoryBarrierWithGroupSync();
    for (uint stride = 32; stride > 0; stride >>= 1) {
        if (lane < stride) {
            [unroll]
            for (uint c = 0; c < 9; ++c) {
                sProjection[c][lane] += sProjection[c][lane + stride];
            }
        }
        GroupMemoryBarrierWithGroupSync();
    }
    if (lane == 0) {
        gCoefficients[0] = float4(sProjection[0][0], sProjection[1][0].x);
        gCoefficients[1] = float4(sProjection[1][0].yz, sProjection[2][0].xy);
        gCoefficients[2] = float4(sProjection[2][0].z, sProjection[3][0]);
        gCoefficients[3] = float4(sProjection[4][0], sProjection[5][0].x);
        gCoefficients[4] = float4(sProjection[5][0].yz, sProjection[6][0].xy);
        gCoefficients[5] = float4(sProjection[6][0].z, sProjection[7][0]);
        gCoefficients[6] = float4(sProjection[8][0], 0.0);
    }
}
