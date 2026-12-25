#include "ssao_blur.hlsli"

CONJURE_IMAGE_FORMAT_R8
RWTexture2D<float> gAmbientOcclusionOut : register(u0, space0);

[numthreads(8, 8, 1)]
void cs_vertical(uint3 threadId : SV_DispatchThreadID) {
    float mean = 0.0;
    if (!blur_visibility(threadId.xy, true, mean)) {
        return;
    }
    // Intensity 0 turns the term off. pow(0, 0) is undefined on the GPU.
    float intensity = gView.ssaoParams.y;
    gAmbientOcclusionOut[threadId.xy] = intensity > 0.0 ? pow(saturate(mean), intensity) : 1.0;
}
