#include "ssao_blur.hlsli"

// Preserve visibility above one until the vertical pass averages all 16 rotations.
CONJURE_IMAGE_FORMAT_R16F
RWTexture2D<float> gAmbientOcclusionOut : register(u0, space0);

[numthreads(8, 8, 1)]
void cs_horizontal(uint3 threadId : SV_DispatchThreadID) {
    float mean = 0.0;
    if (blur_visibility(threadId.xy, false, mean)) {
        gAmbientOcclusionOut[threadId.xy] = mean;
    }
}
