// Both coordinates include their endpoints. beam() applies the inverse mapping.
#define CONJURE_BUILD_TRANSMISSION
#include "skylight_air.hlsli"

CONJURE_IMAGE_FORMAT_RGBA16F
RWTexture2D<float4> gDestination : register(u0, space0);

[numthreads(8, 8, 1)]
void cs_main(uint3 id : SV_DispatchThreadID) {
    uint width;
    uint height;
    gDestination.GetDimensions(width, height);
    float2 uv = float2(id.xy) / float2(width - 1, height - 1);
    float h = AIR_TOP * uv.y * uv.y;
    float low = max(-1.0, tangent_cosine(h) - 0.5 * SUN_PENUMBRA);
    float mu = lerp(low, 1.0, uv.x * uv.x);
    gDestination[id.xy] = float4(transmission(h, mu), 1.0);
}
