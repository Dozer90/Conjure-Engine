// Dear ImGui backend (docs/design/02_renderer.md 3.11, R16): pixel-space vertices projected by the
// orthographic matrix in the push constants (display position and size), premultiplied alpha
// blending, one texture per draw command.
//
// Colour (code sweep F400, option B): every swapchain is RGBA8_UNORM, so ImGui's vertex colours,
// which are display-referred, land as authored and blend in sRGB space as ImGui intends. A texture in an
// *_SRGB format (a render target such as the viewport's picture, a thumbnail) is decoded to linear by the
// sampler; for such a draw the backend sets CONJURE_IMGUI_FLAG_ENCODE_SRGB and the texel is encoded again
// before it meets the vertex colour. The font atlas and UNORM textures pass through. On an *_SRGB target
// the flag is never set (the hardware encodes everything on write).

#include "common.hlsli"
#include "colour.hlsli"

// The push-constant block and its flags (gpu_types.h IMGUI_CONSTANTS_SIZE, IMGUI_FLAG_*; test_gpu_types.cpp
// compares them). Scalars only, so the D3D12 and Vulkan layouts of the block agree.
#define CONJURE_IMGUI_CONSTANTS_SIZE 32
#define CONJURE_IMGUI_FLAG_ENCODE_SRGB 1
#define CONJURE_IMGUI_FLAG_PREMULTIPLIED 2

CONJURE_PUSH_CONSTANTS(imgui_constants, b1) {
    float2 gDisplayPosition;
    float2 gDisplaySize;
    uint gImGuiFlags;
    uint gImGuiPadding0;
    uint gImGuiPadding1;
    uint gImGuiPadding2;
};

Texture2D gImGuiTexture : register(t0, space0);
SamplerState gImGuiSampler : register(s0, space0);

struct imgui_vertex_input {
    float2 position : POSITION;
    float2 uv : TEXCOORD;
    uint colour : COLOR;
};

struct imgui_output {
    float4 position : SV_Position;
    float2 uv : TEXCOORD;
    float4 colour : COLOR;
};

imgui_output vs_main(imgui_vertex_input vertex) {
    imgui_output output;
    float2 ndc = (vertex.position - gDisplayPosition) / max(gDisplaySize, 1.0) * float2(2.0, -2.0) + float2(-1.0, 1.0);
    output.position = float4(ndc, 0.0, 1.0);
    output.uv = vertex.uv;
    output.colour = float4(vertex.colour & 0xFF, (vertex.colour >> 8) & 0xFF, (vertex.colour >> 16) & 0xFF, (vertex.colour >> 24) & 0xFF) / 255.0;
    return output;
}

float4 ps_main(imgui_output input) : SV_Target0 {
    float4 texel = gImGuiTexture.Sample(gImGuiSampler, input.uv);
    if ((gImGuiFlags & CONJURE_IMGUI_FLAG_ENCODE_SRGB) != 0) {
        texel.rgb = linear_to_srgb(texel.rgb);
    }
    float4 colour = input.colour * texel;
    // A Scene target already includes surface coverage. Only the vertex tint needs premultiplying.
    float opacity = (gImGuiFlags & CONJURE_IMGUI_FLAG_PREMULTIPLIED) != 0 ? input.colour.a : colour.a;
    return float4(colour.rgb * opacity, colour.a);
}
