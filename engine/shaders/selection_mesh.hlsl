// The main instance range, material and projection of the unjittered Scene view. The mask
// supersamples in raster space only. Match the main pass's texture footprint for alpha testing.
#include "mesh_pass.hlsli"
// The mesh layout's t6 carries the resolved scene depth for this pass.
#define CONJURE_SELECTION_DEPTH gAmbientOcclusion
#include "selection.hlsli"

struct selection_mesh_output {
    float4 position : SV_Position;
    float2 uv0 : TEXCOORD;
    float2 uv1 : LIGHTMAP;
    float alpha : COLOR;
    nointerpolation float group : TEXCOORD2;
};

selection_mesh_output vs_main(mesh_vertex vertex, uint instanceId : SV_InstanceID) {
    gpu_instance instance = gInstances[gDrawFirstInstance + instanceId];
    selection_mesh_output output;
    output.position = mul(float4(transform_point(instance, vertex.position), 1.0), gView.clipFromWorld);
    output.uv0 = vertex.uv0;
    output.uv1 = vertex.uv1;
    output.alpha = vertex.colour.a * instance.colour.a;
    output.group = instance.normal2.w;
    return output;
}

float ps_main(selection_mesh_output input) : SV_Target0 {
    float2 slope = selection_depth_slope(input.position.z);
    // draw_variant: 0 opaque, 1 masked, 2 blended.
    if (gDrawFlags != 0) {
        float alpha = gMaterial.baseColourFactor.a * input.alpha;
        if (material_has_texture(CONJURE_TEXTURE_BASE_COLOUR)) {
            float2 uv = material_uv(0, input.uv0, input.uv1);
            alpha *= gBaseColourTexture.SampleBias(gMaterialSampler, uv, log2(gDrawParam0)).a;
        }
        if (gDrawFlags == 1 ? alpha < material_alpha_cutoff() : alpha <= 0.0) {
            discard;
        }
    }
    return selection_group(input.group, input.position, slope);
}
