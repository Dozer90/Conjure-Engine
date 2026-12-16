// Game UI (docs/design/19_ui_system.md 13.3): ui_pass draws each UI command after the view's blit into a
// display-referred target (RGBA8_UNORM or BGRA8_UNORM), so the vertex colours, which are display-referred as
// authored, blend in display space as authoring tools and the CPU goldens do. Pixel-space vertices are projected by
// the target size in the push constants; the material is a push constant too (no permutations); the output is
// premultiplied for the ONE, ONE_MINUS_SRC_ALPHA blend, equal on colour to a straight blend.
//
// Materials: SOLID is the vertex colour. IMAGE multiplies it by the texture; a texture whose samples are linear (an
// *_SRGB format, decoded by the sampler, or a float format) has CONJURE_UI_FLAG_ENCODE_SRGB set and is encoded again
// before it meets the vertex colour, as imgui.hlsl does. SDF_TEXT multiplies the vertex alpha by the coverage of an
// R8 signed distance field page and COVERAGE_TEXT by the coverage an R8 page stores (ui_coverage.hlsli), both applied
// in display space and never linearised.

#include "common.hlsli"
#include "colour.hlsli"
#include "ui_coverage.hlsli"

// The push-constant block, its materials and flags (gpu_types.h UI_CONSTANTS_SIZE, UI_MATERIAL_*, UI_FLAG_*;
// test_gpu_types.cpp compares them). Scalars only, so the D3D12 and Vulkan layouts of the block agree.
#define CONJURE_UI_CONSTANTS_SIZE 32
#define CONJURE_UI_MATERIAL_SOLID 0
#define CONJURE_UI_MATERIAL_IMAGE 1
#define CONJURE_UI_MATERIAL_SDF_TEXT 2
#define CONJURE_UI_MATERIAL_COVERAGE_TEXT 3
#define CONJURE_UI_FLAG_ENCODE_SRGB 1

CONJURE_PUSH_CONSTANTS(ui_constants, b1) {
    float2 gUiTargetSize;
    uint gUiMaterial;
    uint gUiFlags;
    float gUiEdgeGain;
    uint gUiPadding0;
    uint gUiPadding1;
    uint gUiPadding2;
};

Texture2D gUiTexture : register(t0, space0);
SamplerState gUiSampler : register(s0, space0);

struct ui_vertex_input {
    float2 position : POSITION;
    float2 uv : TEXCOORD;
    uint colour : COLOR;
};

struct ui_output {
    float4 position : SV_Position;
    float2 uv : TEXCOORD;
    float4 colour : COLOR;
};

ui_output vs_main(ui_vertex_input vertex) {
    ui_output output;
    float2 ndc = vertex.position / max(gUiTargetSize, 1.0) * float2(2.0, -2.0) + float2(-1.0, 1.0);
    output.position = float4(ndc, 0.0, 1.0);
    output.uv = vertex.uv;
    uint colour = vertex.colour;
    output.colour = float4(colour & 0xFF, (colour >> 8) & 0xFF, (colour >> 16) & 0xFF, (colour >> 24) & 0xFF) / 255.0;
    return output;
}

float4 ps_main(ui_output input) : SV_Target0 {
    float4 colour = input.colour;
    if (gUiMaterial == CONJURE_UI_MATERIAL_IMAGE) {
        float4 texel = gUiTexture.Sample(gUiSampler, input.uv);
        if ((gUiFlags & CONJURE_UI_FLAG_ENCODE_SRGB) != 0) {
            texel.rgb = linear_to_srgb(texel.rgb);
        }
        colour *= texel;
    } else if (gUiMaterial == CONJURE_UI_MATERIAL_SDF_TEXT) {
        float distanceByte = gUiTexture.Sample(gUiSampler, input.uv).r * 255.0;
        colour.a *= ui_sdf_coverage(distanceByte, gUiEdgeGain);
    } else if (gUiMaterial == CONJURE_UI_MATERIAL_COVERAGE_TEXT) {
        colour.a *= ui_r8_coverage(gUiTexture.Sample(gUiSampler, input.uv).r);
    }
    return float4(colour.rgb * colour.a, colour.a);
}
