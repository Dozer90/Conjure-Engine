#include "renderer/pipeline_cache.h"
#include "renderer/display_encoding.h"
#include "renderer/gpu_types.h"
#include "renderer/shader_program_loader.h"
#include "conjure/renderer/debug_draw.h"
#include "conjure/renderer/mesh_asset.h"
#include "conjure/renderer/renderer_error.h"
#include "conjure/renderer/sprite_batch.h"
#include "conjure/renderer/ui_draw_list.h"

#include "rhi/texture_format_mapping.h"
#include "conjure/core/assert.h"
#include "conjure/core/error.h"

#include <cstddef>
#include <initializer_list>
#include <string_view>
#include <utility>

using namespace conjure;
using namespace conjure::renderer;

namespace {
    // Shadow map bias (design 3.4: 2 units and 2x slope), negated for reverse-Z: the rasteriser adds
    // the bias to the stored depth, and under near = 1 a stored occluder must move away from the
    // light (smaller depth) to stop self-shadowing, not toward it.
    constexpr int SHADOW_DEPTH_BIAS = -2;
    constexpr f32 SHADOW_SLOPE_SCALED_BIAS = -2.0f;

    [[nodiscard]] nvrhi::DepthStencilState depth_state(bool test, bool write, nvrhi::ComparisonFunc function) {
        nvrhi::DepthStencilState state = {};
        state.depthTestEnable = test;
        state.depthWriteEnable = write;
        state.depthFunc = function;
        state.stencilEnable = false;
        return state;
    }

    [[nodiscard]] nvrhi::BlendState::RenderTarget premultiplied_blend() {
        nvrhi::BlendState::RenderTarget target = {};
        target.blendEnable = true;
        target.srcBlend = nvrhi::BlendFactor::One;
        target.destBlend = nvrhi::BlendFactor::InvSrcAlpha;
        target.blendOp = nvrhi::BlendOp::Add;
        target.srcBlendAlpha = nvrhi::BlendFactor::One;
        target.destBlendAlpha = nvrhi::BlendFactor::InvSrcAlpha;
        target.blendOpAlpha = nvrhi::BlendOp::Add;
        return target;
    }

    [[nodiscard]] nvrhi::BlendState::RenderTarget alpha_blend() {
        nvrhi::BlendState::RenderTarget target = {};
        target.blendEnable = true;
        target.srcBlend = nvrhi::BlendFactor::SrcAlpha;
        target.destBlend = nvrhi::BlendFactor::InvSrcAlpha;
        target.blendOp = nvrhi::BlendOp::Add;
        target.srcBlendAlpha = nvrhi::BlendFactor::One;
        target.destBlendAlpha = nvrhi::BlendFactor::InvSrcAlpha;
        target.blendOpAlpha = nvrhi::BlendOp::Add;
        return target;
    }

    /// <summary>
    /// What shader_asset::find_built_in takes: the identity of one program of the built-in table.
    /// </summary>
    struct program_key {
        std::string_view name = "";
        std::string_view pixelDefines = "";
        std::string_view vertexDefines = "";
    };

    // The blit into a target that takes the sample as it is, and the one into a target that stores display values
    // the hardware does not encode (shader_encodes_srgb). Their vertex stages are the same blob.
    constexpr program_key BLIT_PROGRAM = {"blit", "ENCODE_SRGB=0", ""};
    constexpr program_key ENCODING_BLIT_PROGRAM = {"blit", "ENCODE_SRGB=1", ""};
    constexpr program_key CLEAR_PROGRAM = {"clear", "", ""};
    constexpr program_key UI_PROGRAM = {"ui", "", ""};

    [[nodiscard]] program_key key_of(graphics_variant variant) noexcept {
        switch (variant) {
            case graphics_variant::SHADOW_DEPTH:
                return {"shadow_depth", "", "ALPHA_MASK=0"};
            case graphics_variant::SHADOW_DEPTH_MASKED:
                return {"shadow_depth", "ALPHA_MASK=1", "ALPHA_MASK=1"};
            case graphics_variant::DEPTH_PREPASS:
                return {"depth_prepass", "ALPHA_MASK=0", ""};
            case graphics_variant::DEPTH_PREPASS_MASKED:
                return {"depth_prepass", "ALPHA_MASK=1", ""};
            case graphics_variant::FORWARD_OPAQUE:
            case graphics_variant::FORWARD_BLEND:
                return {"forward_pbr", "ALPHA_MASK=0", ""};
            case graphics_variant::FORWARD_MASKED:
                return {"forward_pbr", "ALPHA_MASK=1", ""};
            case graphics_variant::SKYBOX:
                return {"skybox", "", ""};
            case graphics_variant::WORLD_SPRITES:
            case graphics_variant::WORLD_PARTICLES_ADDITIVE:
            case graphics_variant::SCREEN_SPRITES:
                return {"sprite", "", ""};
            case graphics_variant::DEBUG_DEPTH_TESTED:
            case graphics_variant::DEBUG_OVERLAY:
                return {"debug_draw", "", ""};
            case graphics_variant::TONEMAP:
                return {"tonemap", "", ""};
            case graphics_variant::BRDF_LUT:
                return {"ibl_brdf_lut", "", ""};
            case graphics_variant::DEPTH_RESOLVE:
                return {"msaa_depth_resolve", "", ""};
            case graphics_variant::FXAA:
                return {"fxaa", "", ""};
            case graphics_variant::SELECTION_MESH:
                return {"selection_mesh", "", ""};
            case graphics_variant::SELECTION_SPRITE:
                return {"sprite", "SELECTION=1", ""};
            case graphics_variant::SELECTION_EDGE:
                return {"selection_edge", "", ""};
            case graphics_variant::COUNT:
                break;
        }
        return {};
    }

    [[nodiscard]] program_key key_of(compute_variant variant) noexcept {
        switch (variant) {
            case compute_variant::LIGHT_CULL:
                return {"light_cull", "", ""};
            case compute_variant::SSAO_GTAO:
                return {"ssao_gtao", "", ""};
            case compute_variant::SSAO_BLUR_H:
                return {"ssao_blur_h", "", ""};
            case compute_variant::SSAO_BLUR_V:
                return {"ssao_blur_v", "", ""};
            case compute_variant::EXPOSURE_HISTOGRAM:
                return {"exposure_histogram", "", ""};
            case compute_variant::EXPOSURE_ADAPT:
                return {"exposure_adapt", "", ""};
            case compute_variant::BLOOM_DOWN:
                return {"bloom_down", "", ""};
            case compute_variant::BLOOM_UP:
                return {"bloom_up", "", ""};
            case compute_variant::LIGHT_CULL_MSAA:
                return {"light_cull_msaa", "", ""};
            case compute_variant::MSAA_HDR_RESOLVE:
                return {"msaa_hdr_resolve", "", ""};
            case compute_variant::COUNT:
                break;
        }
        return {};
    }

    /// <summary>
    /// The program of a key, looked up in shader_asset's built-in table without a shader library.
    /// </summary>
    [[nodiscard]] core::result<shader_asset> find_program(const program_key &key) {
        return shader_asset::find_built_in(key.name, key.pixelDefines, key.vertexDefines);
    }

    /// <summary>
    /// The program of a key, checked whole against the shader library (resolve_built_in_program).
    /// </summary>
    [[nodiscard]] core::result<shader_asset> resolve(rhi::shader_library &shaders, const program_key &key) {
        return resolve_built_in_program(shaders, key.name, key.pixelDefines, key.vertexDefines);
    }
}

const char *conjure::renderer::to_string(graphics_variant variant) noexcept {
    switch (variant) {
        case graphics_variant::SHADOW_DEPTH:
            return "SHADOW_DEPTH";
        case graphics_variant::SHADOW_DEPTH_MASKED:
            return "SHADOW_DEPTH_MASKED";
        case graphics_variant::DEPTH_PREPASS:
            return "DEPTH_PREPASS";
        case graphics_variant::DEPTH_PREPASS_MASKED:
            return "DEPTH_PREPASS_MASKED";
        case graphics_variant::FORWARD_OPAQUE:
            return "FORWARD_OPAQUE";
        case graphics_variant::FORWARD_MASKED:
            return "FORWARD_MASKED";
        case graphics_variant::FORWARD_BLEND:
            return "FORWARD_BLEND";
        case graphics_variant::SKYBOX:
            return "SKYBOX";
        case graphics_variant::WORLD_SPRITES:
            return "WORLD_SPRITES";
        case graphics_variant::WORLD_PARTICLES_ADDITIVE:
            return "WORLD_PARTICLES_ADDITIVE";
        case graphics_variant::SCREEN_SPRITES:
            return "SCREEN_SPRITES";
        case graphics_variant::DEBUG_DEPTH_TESTED:
            return "DEBUG_DEPTH_TESTED";
        case graphics_variant::DEBUG_OVERLAY:
            return "DEBUG_OVERLAY";
        case graphics_variant::TONEMAP:
            return "TONEMAP";
        case graphics_variant::BRDF_LUT:
            return "BRDF_LUT";
        case graphics_variant::DEPTH_RESOLVE:
            return "DEPTH_RESOLVE";
        case graphics_variant::FXAA:
            return "FXAA";
        case graphics_variant::SELECTION_MESH:
            return "SELECTION_MESH";
        case graphics_variant::SELECTION_SPRITE:
            return "SELECTION_SPRITE";
        case graphics_variant::SELECTION_EDGE:
            return "SELECTION_EDGE";
        case graphics_variant::COUNT:
            break;
    }
    return "COUNT";
}

const char *conjure::renderer::to_string(compute_variant variant) noexcept {
    switch (variant) {
        case compute_variant::LIGHT_CULL:
            return "LIGHT_CULL";
        case compute_variant::SSAO_GTAO:
            return "SSAO_GTAO";
        case compute_variant::SSAO_BLUR_H:
            return "SSAO_BLUR_H";
        case compute_variant::SSAO_BLUR_V:
            return "SSAO_BLUR_V";
        case compute_variant::EXPOSURE_HISTOGRAM:
            return "EXPOSURE_HISTOGRAM";
        case compute_variant::EXPOSURE_ADAPT:
            return "EXPOSURE_ADAPT";
        case compute_variant::BLOOM_DOWN:
            return "BLOOM_DOWN";
        case compute_variant::BLOOM_UP:
            return "BLOOM_UP";
        case compute_variant::LIGHT_CULL_MSAA:
            return "LIGHT_CULL_MSAA";
        case compute_variant::MSAA_HDR_RESOLVE:
            return "MSAA_HDR_RESOLVE";
        case compute_variant::COUNT:
            break;
    }
    return "COUNT";
}

/*===========================================================================*/
/*===========================================================================*/
// pipeline_cache

pipeline_cache::pipeline_cache(create_tag) {}

pipeline_cache::~pipeline_cache() {}

nvrhi::FramebufferInfo pipeline_cache::framebuffer_info(graphics_variant variant, u32 sampleCount) noexcept {
    nvrhi::FramebufferInfo info = {};
    info.sampleCount = sampleCount;
    switch (variant) {
        case graphics_variant::SHADOW_DEPTH:
        case graphics_variant::SHADOW_DEPTH_MASKED: {
            info.depthFormat = nvrhi::Format::D32;
            break;
        }
        // The depth resolve writes the single-sample depth and view normals the prepass writes at 1x.
        case graphics_variant::DEPTH_PREPASS:
        case graphics_variant::DEPTH_PREPASS_MASKED:
        case graphics_variant::DEPTH_RESOLVE: {
            info.addColorFormat(nvrhi::Format::RG16_SNORM);
            info.depthFormat = nvrhi::Format::D32;
            break;
        }
        case graphics_variant::FORWARD_OPAQUE:
        case graphics_variant::FORWARD_MASKED:
        case graphics_variant::FORWARD_BLEND:
        case graphics_variant::SKYBOX:
        case graphics_variant::WORLD_SPRITES:
        case graphics_variant::WORLD_PARTICLES_ADDITIVE:
        case graphics_variant::DEBUG_DEPTH_TESTED:
        case graphics_variant::DEBUG_OVERLAY: {
            info.addColorFormat(nvrhi::Format::RGBA16_FLOAT);
            info.depthFormat = nvrhi::Format::D32;
            break;
        }
        case graphics_variant::SELECTION_MESH:
        case graphics_variant::SELECTION_SPRITE: {
            info.addColorFormat(nvrhi::Format::R32_FLOAT);
            info.depthFormat = nvrhi::Format::D32;
            break;
        }
        case graphics_variant::SELECTION_EDGE:
        case graphics_variant::SCREEN_SPRITES:
        case graphics_variant::TONEMAP:
        case graphics_variant::FXAA: {
            info.addColorFormat(nvrhi::Format::SRGBA8_UNORM);
            break;
        }
        case graphics_variant::BRDF_LUT: {
            info.addColorFormat(nvrhi::Format::RG16_FLOAT);
            break;
        }
        case graphics_variant::COUNT: {
            break;
        }
    }
    return info;
}

core::result<std::unique_ptr<pipeline_cache>> pipeline_cache::create(
  nvrhi::IDevice &device,
  rhi::shader_library &shaders,
  const binding_layouts &layouts
) {
    std::unique_ptr<pipeline_cache> cache = std::make_unique<pipeline_cache>(create_tag{});
    cache->mDevice = &device;
    cache->mShaders = &shaders;
    cache->mLayouts = &layouts;
    CONJURE_TRY(cache->create_input_layouts());
    CONJURE_TRY(cache->create_graphics_set(false));
    for (usize index = 0; index < COMPUTE_COUNT; ++index) {
        CONJURE_TRY(cache->create_compute(static_cast<compute_variant>(index)));
    }
    // The two blit programs differ in their pixel stage only: both pipelines share the plain one's vertex shader.
    CONJURE_TRY_ASSIGN(const shader_asset blitProgram, resolve(shaders, BLIT_PROGRAM));
    CONJURE_TRY_ASSIGN(const shader_asset encodingBlitProgram, resolve(shaders, ENCODING_BLIT_PROGRAM));
    CONJURE_TRY_ASSIGN(
      cache->mBlitVertex,
      create_program_shader(device, shaders, blitProgram, nvrhi::ShaderType::Vertex)
    );
    CONJURE_TRY_ASSIGN(
      cache->mBlitPixel,
      create_program_shader(device, shaders, blitProgram, nvrhi::ShaderType::Pixel)
    );
    CONJURE_TRY_ASSIGN(
      cache->mBlitPixelEncode,
      create_program_shader(device, shaders, encodingBlitProgram, nvrhi::ShaderType::Pixel)
    );
    CONJURE_TRY_ASSIGN(const shader_asset clearProgram, resolve(shaders, CLEAR_PROGRAM));
    CONJURE_TRY_ASSIGN(
      cache->mClearVertex,
      create_program_shader(device, shaders, clearProgram, nvrhi::ShaderType::Vertex)
    );
    CONJURE_TRY_ASSIGN(
      cache->mClearPixel,
      create_program_shader(device, shaders, clearProgram, nvrhi::ShaderType::Pixel)
    );
    CONJURE_TRY(cache->create_ui_shaders());
    cache->mSampleCounts = 1;
    return cache;
}

core::result<shader_asset> pipeline_cache::program_of(graphics_variant variant) {
    return find_program(key_of(variant));
}

core::result<shader_asset> pipeline_cache::program_of(compute_variant variant) {
    return find_program(key_of(variant));
}

core::result<shader_asset> pipeline_cache::blit_program() {
    return find_program(BLIT_PROGRAM);
}

core::result<shader_asset> pipeline_cache::encoding_blit_program() {
    return find_program(ENCODING_BLIT_PROGRAM);
}

core::result<shader_asset> pipeline_cache::clear_program() {
    return find_program(CLEAR_PROGRAM);
}

core::result<void> pipeline_cache::create_ui_shaders() {
    CONJURE_TRY_ASSIGN(const shader_asset program, resolve(*mShaders, UI_PROGRAM));
    CONJURE_TRY_ASSIGN(mUiVertex, create_program_shader(*mDevice, *mShaders, program, nvrhi::ShaderType::Vertex));
    CONJURE_TRY_ASSIGN(mUiPixel, create_program_shader(*mDevice, *mShaders, program, nvrhi::ShaderType::Pixel));
    const std::array<nvrhi::VertexAttributeDesc, 3> attributes = {
      nvrhi::VertexAttributeDesc()
        .setName("POSITION")
        .setFormat(nvrhi::Format::RG32_FLOAT)
        .setOffset(offsetof(ui_vertex, position))
        .setElementStride(sizeof(ui_vertex)),
      nvrhi::VertexAttributeDesc()
        .setName("TEXCOORD")
        .setFormat(nvrhi::Format::RG32_FLOAT)
        .setOffset(offsetof(ui_vertex, uv))
        .setElementStride(sizeof(ui_vertex)),
      nvrhi::VertexAttributeDesc()
        .setName("COLOR")
        .setFormat(nvrhi::Format::R32_UINT)
        .setOffset(offsetof(ui_vertex, colour))
        .setElementStride(sizeof(ui_vertex)),
    };
    mUiLayout = mDevice->createInputLayout(attributes.data(), static_cast<u32>(attributes.size()), mUiVertex.Get());
    if (mUiLayout == nullptr) {
        return core::make_error(
          renderer_error::PIPELINE_CREATION_FAILED,
          "the ui input layout was refused by the device"
        );
    }
    return core::result<void>();
}

core::result<nvrhi::ShaderHandle> pipeline_cache::create_vertex_shader(graphics_variant variant) {
    CONJURE_TRY_ASSIGN(const shader_asset program, resolve(*mShaders, key_of(variant)));
    return create_program_shader(*mDevice, *mShaders, program, nvrhi::ShaderType::Vertex);
}

core::result<void> pipeline_cache::create_input_layouts() {
    // The input layout needs a vertex shader for reflection on some backends; each layout takes the
    // one of a variant that draws with it. The forward vertex shader covers every mesh attribute.
    nvrhi::ShaderHandle meshVertex = nullptr;
    CONJURE_TRY_ASSIGN(meshVertex, create_vertex_shader(graphics_variant::FORWARD_OPAQUE));
    const std::array<nvrhi::VertexAttributeDesc, 6> meshAttributes = {
      nvrhi::VertexAttributeDesc()
        .setName("POSITION")
        .setFormat(nvrhi::Format::RGB32_FLOAT)
        .setBufferIndex(0)
        .setOffset(0)
        .setElementStride(sizeof(math::vec3)),
      nvrhi::VertexAttributeDesc()
        .setName("NORMAL")
        .setFormat(nvrhi::Format::RGBA16_SNORM)
        .setBufferIndex(1)
        .setOffset(offsetof(packed_vertex_attributes, normal))
        .setElementStride(sizeof(packed_vertex_attributes)),
      nvrhi::VertexAttributeDesc()
        .setName("TANGENT")
        .setFormat(nvrhi::Format::RGBA16_SNORM)
        .setBufferIndex(1)
        .setOffset(offsetof(packed_vertex_attributes, tangent))
        .setElementStride(sizeof(packed_vertex_attributes)),
      nvrhi::VertexAttributeDesc()
        .setName("TEXCOORD")
        .setFormat(nvrhi::Format::RG32_FLOAT)
        .setBufferIndex(1)
        .setOffset(offsetof(packed_vertex_attributes, uv0))
        .setElementStride(sizeof(packed_vertex_attributes)),
      nvrhi::VertexAttributeDesc()
        .setName("LIGHTMAP")
        .setFormat(nvrhi::Format::RG16_FLOAT)
        .setBufferIndex(1)
        .setOffset(offsetof(packed_vertex_attributes, uv1))
        .setElementStride(sizeof(packed_vertex_attributes)),
      nvrhi::VertexAttributeDesc()
        .setName("COLOR")
        .setFormat(nvrhi::Format::RGBA8_UNORM)
        .setBufferIndex(1)
        .setOffset(offsetof(packed_vertex_attributes, colour))
        .setElementStride(sizeof(packed_vertex_attributes)),
    };
    mMeshLayout = mDevice->createInputLayout(
      meshAttributes.data(),
      static_cast<u32>(meshAttributes.size()),
      meshVertex.Get()
    );
    if (mMeshLayout == nullptr) {
        return core::make_error(
          renderer_error::PIPELINE_CREATION_FAILED,
          "the mesh input layout was refused by the device"
        );
    }

    nvrhi::ShaderHandle shadowVertex = nullptr;
    CONJURE_TRY_ASSIGN(shadowVertex, create_vertex_shader(graphics_variant::SHADOW_DEPTH));
    mPositionLayout = mDevice->createInputLayout(meshAttributes.data(), 1, shadowVertex.Get());
    if (mPositionLayout == nullptr) {
        return core::make_error(
          renderer_error::PIPELINE_CREATION_FAILED,
          "the position-only input layout was refused by the device"
        );
    }

    nvrhi::ShaderHandle spriteVertex = nullptr;
    CONJURE_TRY_ASSIGN(spriteVertex, create_vertex_shader(graphics_variant::WORLD_SPRITES));
    const std::array<nvrhi::VertexAttributeDesc, 3> spriteAttributes = {
      nvrhi::VertexAttributeDesc()
        .setName("POSITION")
        .setFormat(nvrhi::Format::RGB32_FLOAT)
        .setOffset(offsetof(sprite_vertex, position))
        .setElementStride(sizeof(sprite_vertex)),
      nvrhi::VertexAttributeDesc()
        .setName("TEXCOORD")
        .setFormat(nvrhi::Format::RG32_FLOAT)
        .setOffset(offsetof(sprite_vertex, uv))
        .setElementStride(sizeof(sprite_vertex)),
      nvrhi::VertexAttributeDesc()
        .setName("COLOR")
        .setFormat(nvrhi::Format::R32_UINT)
        .setOffset(offsetof(sprite_vertex, colour))
        .setElementStride(sizeof(sprite_vertex)),
    };
    mSpriteLayout = mDevice->createInputLayout(
      spriteAttributes.data(),
      static_cast<u32>(spriteAttributes.size()),
      spriteVertex.Get()
    );
    if (mSpriteLayout == nullptr) {
        return core::make_error(
          renderer_error::PIPELINE_CREATION_FAILED,
          "the sprite input layout was refused by the device"
        );
    }

    nvrhi::ShaderHandle debugVertex = nullptr;
    CONJURE_TRY_ASSIGN(debugVertex, create_vertex_shader(graphics_variant::DEBUG_DEPTH_TESTED));
    const std::array<nvrhi::VertexAttributeDesc, 2> debugAttributes = {
      nvrhi::VertexAttributeDesc()
        .setName("POSITION")
        .setFormat(nvrhi::Format::RGB32_FLOAT)
        .setOffset(offsetof(debug_vertex, position))
        .setElementStride(sizeof(debug_vertex)),
      nvrhi::VertexAttributeDesc()
        .setName("COLOR")
        .setFormat(nvrhi::Format::R32_UINT)
        .setOffset(offsetof(debug_vertex, colour))
        .setElementStride(sizeof(debug_vertex)),
    };
    mDebugLayout = mDevice->createInputLayout(
      debugAttributes.data(),
      static_cast<u32>(debugAttributes.size()),
      debugVertex.Get()
    );
    if (mDebugLayout == nullptr) {
        return core::make_error(
          renderer_error::PIPELINE_CREATION_FAILED,
          "the debug input layout was refused by the device"
        );
    }
    return core::result<void>();
}

core::result<void> pipeline_cache::ensure_selection() {
    if (graphics(graphics_variant::SELECTION_EDGE) != nullptr) {
        return core::result<void>();
    }
    return create_graphics_set(true);
}

core::result<void> pipeline_cache::create_graphics_set(bool selection) {
    // Publish a complete set only. A refused outline pipeline must leave the game's pipelines usable.
    graphics_set created = {};
    graphics_set createdDoubleSided = {};
    for (usize index = 0; index < GRAPHICS_COUNT; ++index) {
        const graphics_variant variant = static_cast<graphics_variant>(index);
        if (is_selection_variant(variant) == selection) {
            CONJURE_TRY(create_graphics(variant, created, createdDoubleSided));
        }
    }
    for (usize index = 0; index < GRAPHICS_COUNT; ++index) {
        if (created[index] == nullptr) {
            continue;
        }
        mGraphics[0][index] = std::move(created[index]);
        ++mPipelinesCreated;
        if (createdDoubleSided[index] != nullptr) {
            mGraphicsDoubleSided[0][index] = std::move(createdDoubleSided[index]);
            ++mPipelinesCreated;
        }
    }
    return core::result<void>();
}

core::result<void> pipeline_cache::create_graphics(
  graphics_variant variant,
  graphics_set &single,
  graphics_set &singleDoubleSided
) {
    CONJURE_TRY_ASSIGN(const shader_asset program, resolve(*mShaders, key_of(variant)));
    nvrhi::GraphicsPipelineDesc desc = {};
    if (variant == graphics_variant::SELECTION_SPRITE) {
        // The world sprite pipeline already owns this vertex shader when the Scene view requests the mask.
        desc.VS = graphics(graphics_variant::WORLD_SPRITES)->getDesc().VS;
    } else {
        CONJURE_TRY_ASSIGN(desc.VS, create_program_shader(*mDevice, *mShaders, program, nvrhi::ShaderType::Vertex));
    }
    // A depth-only program (the unmasked shadow pass) has no pixel stage.
    if (!program.desc().pixelEntry.empty()) {
        CONJURE_TRY_ASSIGN(desc.PS, create_program_shader(*mDevice, *mShaders, program, nvrhi::ShaderType::Pixel));
    }
    desc.primType = nvrhi::PrimitiveType::TriangleList;
    desc.renderState.rasterState.frontCounterClockwise = true;
    desc.renderState.rasterState.cullMode = nvrhi::RasterCullMode::Back;
    desc.renderState.rasterState.depthClipEnable = true;
    desc.renderState.rasterState.scissorEnable = true;
    desc.renderState.depthStencilState = depth_state(true, true, nvrhi::ComparisonFunc::GreaterOrEqual);

    const bool mesh = is_mesh_variant(variant);
    if (mesh) {
        desc.bindingLayouts.push_back(mLayouts->meshView);
        desc.bindingLayouts.push_back(mLayouts->material);
    } else {
        desc.bindingLayouts.push_back(mLayouts->fullscreen);
    }

    switch (variant) {
        case graphics_variant::SHADOW_DEPTH: {
            desc.inputLayout = mPositionLayout;
            desc.renderState.rasterState.depthBias = SHADOW_DEPTH_BIAS;
            desc.renderState.rasterState.slopeScaledDepthBias = SHADOW_SLOPE_SCALED_BIAS;
            break;
        }
        case graphics_variant::SHADOW_DEPTH_MASKED: {
            desc.inputLayout = mMeshLayout;
            desc.renderState.rasterState.depthBias = SHADOW_DEPTH_BIAS;
            desc.renderState.rasterState.slopeScaledDepthBias = SHADOW_SLOPE_SCALED_BIAS;
            break;
        }
        case graphics_variant::SELECTION_MESH: {
            desc.inputLayout = mMeshLayout;
            desc.renderState.rasterState.cullMode = nvrhi::RasterCullMode::None;
            break;
        }
        case graphics_variant::DEPTH_PREPASS:
        case graphics_variant::DEPTH_PREPASS_MASKED: {
            desc.inputLayout = mMeshLayout;
            break;
        }
        case graphics_variant::FORWARD_OPAQUE:
        case graphics_variant::FORWARD_MASKED: {
            desc.inputLayout = mMeshLayout;
            // Depth was laid down by the prepass: equal test, no write.
            desc.renderState.depthStencilState = depth_state(true, false, nvrhi::ComparisonFunc::Equal);
            break;
        }
        case graphics_variant::FORWARD_BLEND: {
            desc.inputLayout = mMeshLayout;
            desc.renderState.depthStencilState = depth_state(true, false, nvrhi::ComparisonFunc::GreaterOrEqual);
            desc.renderState.blendState.targets[0] = alpha_blend();
            break;
        }
        case graphics_variant::SKYBOX: {
            desc.renderState.rasterState.cullMode = nvrhi::RasterCullMode::None;
            desc.renderState.depthStencilState = depth_state(true, false, nvrhi::ComparisonFunc::GreaterOrEqual);
            break;
        }
        case graphics_variant::SELECTION_SPRITE: {
            desc.inputLayout = mSpriteLayout;
            desc.renderState.rasterState.cullMode = nvrhi::RasterCullMode::None;
            // Test against the selected meshes. Between sprites, the last one painted wins as in WORLD_SPRITES.
            desc.renderState.depthStencilState = depth_state(true, false, nvrhi::ComparisonFunc::GreaterOrEqual);
            break;
        }
        case graphics_variant::WORLD_SPRITES:
        case graphics_variant::WORLD_PARTICLES_ADDITIVE: {
            desc.inputLayout = mSpriteLayout;
            desc.renderState.rasterState.cullMode = nvrhi::RasterCullMode::None;
            desc.renderState.depthStencilState = depth_state(true, false, nvrhi::ComparisonFunc::GreaterOrEqual);
            desc.renderState.blendState.targets[0] = premultiplied_blend();
            if (variant == graphics_variant::WORLD_PARTICLES_ADDITIVE) {
                desc.renderState.blendState.targets[0].destBlend = nvrhi::BlendFactor::One;
                // Light adds to HDR, never to the surface weight used by metering and the Scene backdrop.
                desc.renderState.blendState.targets[0].srcBlendAlpha = nvrhi::BlendFactor::Zero;
                desc.renderState.blendState.targets[0].destBlendAlpha = nvrhi::BlendFactor::One;
            }
            break;
        }
        case graphics_variant::SCREEN_SPRITES: {
            desc.inputLayout = mSpriteLayout;
            desc.renderState.rasterState.cullMode = nvrhi::RasterCullMode::None;
            desc.renderState.depthStencilState = depth_state(false, false, nvrhi::ComparisonFunc::Always);
            desc.renderState.blendState.targets[0] = premultiplied_blend();
            break;
        }
        case graphics_variant::DEBUG_DEPTH_TESTED: {
            desc.inputLayout = mDebugLayout;
            desc.primType = nvrhi::PrimitiveType::LineList;
            desc.renderState.rasterState.cullMode = nvrhi::RasterCullMode::None;
            desc.renderState.depthStencilState = depth_state(true, false, nvrhi::ComparisonFunc::GreaterOrEqual);
            desc.renderState.blendState.targets[0] = alpha_blend();
            break;
        }
        case graphics_variant::DEBUG_OVERLAY: {
            desc.inputLayout = mDebugLayout;
            desc.primType = nvrhi::PrimitiveType::LineList;
            desc.renderState.rasterState.cullMode = nvrhi::RasterCullMode::None;
            desc.renderState.depthStencilState = depth_state(false, false, nvrhi::ComparisonFunc::Always);
            desc.renderState.blendState.targets[0] = alpha_blend();
            break;
        }
        case graphics_variant::TONEMAP:
        case graphics_variant::BRDF_LUT:
        case graphics_variant::SELECTION_EDGE:
        case graphics_variant::FXAA: {
            desc.renderState.rasterState.cullMode = nvrhi::RasterCullMode::None;
            desc.renderState.depthStencilState = depth_state(false, false, nvrhi::ComparisonFunc::Always);
            if (variant == graphics_variant::SELECTION_EDGE) {
                desc.renderState.blendState.targets[0] = premultiplied_blend();
            }
            break;
        }
        case graphics_variant::DEPTH_RESOLVE: {
            // Every covered pixel takes the depth the shader chose (SV_Depth): no test, writes on.
            desc.renderState.rasterState.cullMode = nvrhi::RasterCullMode::None;
            desc.renderState.depthStencilState = depth_state(true, true, nvrhi::ComparisonFunc::Always);
            break;
        }
        case graphics_variant::COUNT: {
            break;
        }
    }

    const nvrhi::FramebufferInfo info = framebuffer_info(variant);
    const usize index = static_cast<usize>(variant);
    single[index] = mDevice->createGraphicsPipeline(desc, info);
    if (single[index] == nullptr) {
        return core::make_error(
          renderer_error::PIPELINE_CREATION_FAILED,
          "pipeline {} was refused by the device",
          to_string(variant)
        );
    }
    if (has_cull_variants(variant)) {
        desc.renderState.rasterState.cullMode = nvrhi::RasterCullMode::None;
        singleDoubleSided[index] = mDevice->createGraphicsPipeline(desc, info);
        if (singleDoubleSided[index] == nullptr) {
            return core::make_error(
              renderer_error::PIPELINE_CREATION_FAILED,
              "pipeline {} (double-sided) was refused by the device",
              to_string(variant)
            );
        }
    }
    return core::result<void>();
}

core::result<void> pipeline_cache::create_compute(compute_variant variant) {
    CONJURE_TRY_ASSIGN(const shader_asset program, resolve(*mShaders, key_of(variant)));
    nvrhi::ComputePipelineDesc desc = {};
    CONJURE_TRY_ASSIGN(desc.CS, create_program_shader(*mDevice, *mShaders, program, nvrhi::ShaderType::Compute));
    switch (variant) {
        case compute_variant::LIGHT_CULL:
        case compute_variant::LIGHT_CULL_MSAA: {
            desc.bindingLayouts.push_back(mLayouts->lightCull);
            break;
        }
        case compute_variant::MSAA_HDR_RESOLVE: {
            desc.bindingLayouts.push_back(mLayouts->msaaResolve);
            break;
        }
        case compute_variant::SSAO_GTAO: {
            desc.bindingLayouts.push_back(mLayouts->ssaoGtao);
            break;
        }
        case compute_variant::SSAO_BLUR_H:
        case compute_variant::SSAO_BLUR_V: {
            desc.bindingLayouts.push_back(mLayouts->ssao);
            break;
        }
        case compute_variant::EXPOSURE_HISTOGRAM: {
            desc.bindingLayouts.push_back(mLayouts->exposureHistogram);
            break;
        }
        case compute_variant::EXPOSURE_ADAPT: {
            desc.bindingLayouts.push_back(mLayouts->exposureAdapt);
            break;
        }
        case compute_variant::BLOOM_DOWN:
        case compute_variant::BLOOM_UP: {
            desc.bindingLayouts.push_back(mLayouts->bloom);
            break;
        }
        case compute_variant::COUNT: {
            break;
        }
    }
    const usize index = static_cast<usize>(variant);
    mCompute[index] = mDevice->createComputePipeline(desc);
    if (mCompute[index] == nullptr) {
        return core::make_error(
          renderer_error::PIPELINE_CREATION_FAILED,
          "compute pipeline {} was refused by the device",
          to_string(variant)
        );
    }
    ++mPipelinesCreated;
    return core::result<void>();
}

nvrhi::IGraphicsPipeline *pipeline_cache::graphics(
  graphics_variant variant,
  bool doubleSided,
  u32 sampleCount,
  bool mirrored
) const noexcept {
    if (variant >= graphics_variant::COUNT) {
        return nullptr;
    }
    const usize slot = sample_count_slot(sampleCount);
    if (slot >= SAMPLE_COUNT_SLOTS) {
        return nullptr;
    }
    // Only the multisampled variants are stored in the slots above one sample; the others stay null there.
    const usize index = static_cast<usize>(variant);
    if (has_cull_variants(variant)) {
        if (doubleSided) {
            return mGraphicsDoubleSided[slot][index].Get();
        }
        if (mirrored) {
            return mGraphicsMirrored[slot][index].Get();
        }
    }
    return mGraphics[slot][index].Get();
}

bool pipeline_cache::has_sample_count(u32 sampleCount) const noexcept {
    if (sample_count_slot(sampleCount) >= SAMPLE_COUNT_SLOTS) {
        return false;
    }
    return (mSampleCounts & sampleCount) != 0;
}

core::result<void> pipeline_cache::ensure_sample_count(u32 sampleCount) {
    const usize slot = sample_count_slot(sampleCount);
    if (slot >= SAMPLE_COUNT_SLOTS) {
        return core::make_error(
          core::error_code::INVALID_ARGUMENT,
          "MSAA sample count {} is not 1, 2, 4 or 8",
          sampleCount
        );
    }
    if (has_sample_count(sampleCount)) {
        return core::result<void>();
    }

    // Built aside and stored only when every pipeline of the count exists, so a refusal leaves no partial set.
    graphics_set created = {};
    graphics_set createdDoubleSided = {};
    u32 createdCount = 0;
    for (usize index = 0; index < GRAPHICS_COUNT; ++index) {
        const graphics_variant variant = static_cast<graphics_variant>(index);
        if (!is_multisampled_variant(variant)) {
            continue;
        }
        const nvrhi::FramebufferInfo info = framebuffer_info(variant, sampleCount);
        const bool mesh = is_mesh_variant(variant);
        for (const bool doubleSided : {false, true}) {
            if (doubleSided && !mesh) {
                continue;
            }
            const nvrhi::GraphicsPipelineHandle &single = doubleSided ? mGraphicsDoubleSided[0][index]
              : mGraphics[0][index];
            // create() builds the single-sample pipeline of every variant supporting multisampling.
            CONJURE_ASSERT(single != nullptr, "pipeline {} has no single-sample pipeline", to_string(variant));
            // The single-sample state as it is, plus multisample rasterisation: on D3D12 that turns the debug
            // lines into quadrilateral lines covering samples, as Vulkan draws them; triangles are unaffected.
            nvrhi::GraphicsPipelineDesc desc = single->getDesc();
            desc.renderState.rasterState.multisampleEnable = true;
            nvrhi::GraphicsPipelineHandle pipeline = mDevice->createGraphicsPipeline(desc, info);
            if (pipeline == nullptr) {
                return core::make_error(
                  renderer_error::PIPELINE_CREATION_FAILED,
                  "pipeline {}{} at {} samples was refused by the device",
                  to_string(variant),
                  doubleSided ? " (double-sided)" : "",
                  sampleCount
                );
            }
            graphics_set &target = doubleSided ? createdDoubleSided : created;
            target[index] = std::move(pipeline);
            ++createdCount;
        }
    }

    mGraphics[slot] = std::move(created);
    mGraphicsDoubleSided[slot] = std::move(createdDoubleSided);
    mSampleCounts |= sampleCount;
    mPipelinesCreated += createdCount;
    return core::result<void>();
}

core::result<void> pipeline_cache::ensure_mirrored(u32 sampleCount) {
    if (!has_sample_count(sampleCount)) {
        return core::make_error(core::error_code::INVALID_ARGUMENT, "unprepared mesh sample count {}", sampleCount);
    }
    if ((mMirroredCounts & sampleCount) != 0) {
        return core::result<void>();
    }

    // Reuse the settled shaders, framebuffer formats, depth bias and MSAA state. Publish the whole
    // set together so a rejected pipeline never leaves a partly usable winding in the cache.
    graphics_set created = {};
    for (usize index = 0; index < GRAPHICS_COUNT; ++index) {
        const graphics_variant variant = static_cast<graphics_variant>(index);
        if (!has_cull_variants(variant)) {
            continue;
        }
        const u32 samples = is_multisampled_variant(variant) ? sampleCount : 1u;
        const usize slot = sample_count_slot(samples);
        if (mGraphicsMirrored[slot][index] != nullptr) {
            continue;
        }
        nvrhi::GraphicsPipelineDesc desc = mGraphics[slot][index]->getDesc();
        desc.renderState.rasterState.frontCounterClockwise = false;
        created[index] = mDevice->createGraphicsPipeline(desc, framebuffer_info(variant, samples));
        if (created[index] == nullptr) {
            return core::make_error(
              renderer_error::PIPELINE_CREATION_FAILED,
              "mirrored pipeline {} at {} samples was refused by the device",
              to_string(variant),
              samples
            );
        }
    }
    for (usize index = 0; index < GRAPHICS_COUNT; ++index) {
        if (created[index] != nullptr) {
            const graphics_variant variant = static_cast<graphics_variant>(index);
            const usize slot = is_multisampled_variant(variant) ? sample_count_slot(sampleCount) : 0;
            mGraphicsMirrored[slot][index] = std::move(created[index]);
            ++mPipelinesCreated;
        }
    }
    mMirroredCounts |= sampleCount;
    return core::result<void>();
}

usize pipeline_cache::sample_count_slot(u32 sampleCount) noexcept {
    switch (sampleCount) {
        case 1: {
            return 0;
        }
        case 2: {
            return 1;
        }
        case 4: {
            return 2;
        }
        case 8: {
            return 3;
        }
        default: {
            return SAMPLE_COUNT_SLOTS;
        }
    }
}

nvrhi::IComputePipeline *pipeline_cache::compute(compute_variant variant) const noexcept {
    if (variant >= compute_variant::COUNT) {
        return nullptr;
    }
    return mCompute[static_cast<usize>(variant)].Get();
}

bool pipeline_cache::has_blit(rhi::texture_format targetFormat) const noexcept {
    return mBlit.contains(static_cast<u8>(targetFormat));
}

core::result<nvrhi::IGraphicsPipeline *> pipeline_cache::blit(rhi::texture_format targetFormat) {
    const auto found = mBlit.find(static_cast<u8>(targetFormat));
    if (found != mBlit.end()) {
        return found->second.Get();
    }
    nvrhi::GraphicsPipelineDesc desc = {};
    desc.VS = mBlitVertex;
    desc.PS = shader_encodes_srgb(targetFormat) ? mBlitPixelEncode : mBlitPixel;
    desc.primType = nvrhi::PrimitiveType::TriangleList;
    desc.renderState.rasterState.cullMode = nvrhi::RasterCullMode::None;
    desc.renderState.rasterState.scissorEnable = true;
    desc.renderState.depthStencilState = depth_state(false, false, nvrhi::ComparisonFunc::Always);
    desc.bindingLayouts.push_back(mLayouts->fullscreen);
    nvrhi::FramebufferInfo info = {};
    info.addColorFormat(rhi::to_nvrhi_format(targetFormat));
    nvrhi::GraphicsPipelineHandle pipeline = mDevice->createGraphicsPipeline(desc, info);
    if (pipeline == nullptr) {
        return core::make_error(
          renderer_error::PIPELINE_CREATION_FAILED,
          "blit pipeline for {} was refused by the device",
          rhi::to_string(targetFormat)
        );
    }
    ++mPipelinesCreated;
    nvrhi::IGraphicsPipeline *raw = pipeline.Get();
    mBlit.emplace(static_cast<u8>(targetFormat), std::move(pipeline));
    return raw;
}

core::result<nvrhi::IGraphicsPipeline *> pipeline_cache::ui(rhi::texture_format targetFormat) {
    if (!ui_target_is_display_referred(targetFormat)) {
        return core::make_error(
          core::error_code::INVALID_ARGUMENT,
          "no ui pipeline for {}: UI draws only into a display-referred target (RGBA8_UNORM or BGRA8_UNORM)",
          rhi::to_string(targetFormat)
        );
    }
    const auto found = mUi.find(static_cast<u8>(targetFormat));
    if (found != mUi.end()) {
        return found->second.Get();
    }
    // Premultiplied output (ui.hlsl), the imgui_renderer precedent: equal on colour to a straight blend, which is
    // what the CPU goldens draw. Two-dimensional pixel-space triangles of either winding, no depth.
    nvrhi::GraphicsPipelineDesc desc = {};
    desc.VS = mUiVertex;
    desc.PS = mUiPixel;
    desc.inputLayout = mUiLayout;
    desc.primType = nvrhi::PrimitiveType::TriangleList;
    desc.renderState.rasterState.cullMode = nvrhi::RasterCullMode::None;
    desc.renderState.rasterState.scissorEnable = true;
    desc.renderState.depthStencilState = depth_state(false, false, nvrhi::ComparisonFunc::Always);
    nvrhi::BlendState::RenderTarget &blend = desc.renderState.blendState.targets[0];
    blend.blendEnable = true;
    blend.srcBlend = nvrhi::BlendFactor::One;
    blend.destBlend = nvrhi::BlendFactor::InvSrcAlpha;
    blend.srcBlendAlpha = nvrhi::BlendFactor::One;
    blend.destBlendAlpha = nvrhi::BlendFactor::InvSrcAlpha;
    desc.bindingLayouts.push_back(mLayouts->ui);
    nvrhi::FramebufferInfo info = {};
    info.addColorFormat(rhi::to_nvrhi_format(targetFormat));
    nvrhi::GraphicsPipelineHandle pipeline = mDevice->createGraphicsPipeline(desc, info);
    if (pipeline == nullptr) {
        return core::make_error(
          renderer_error::PIPELINE_CREATION_FAILED,
          "ui pipeline for {} was refused by the device",
          rhi::to_string(targetFormat)
        );
    }
    ++mPipelinesCreated;
    nvrhi::IGraphicsPipeline *raw = pipeline.Get();
    mUi.emplace(static_cast<u8>(targetFormat), std::move(pipeline));
    return raw;
}

core::result<nvrhi::IGraphicsPipeline *> pipeline_cache::clear(rhi::texture_format targetFormat) {
    const auto found = mClear.find(static_cast<u8>(targetFormat));
    if (found != mClear.end()) {
        return found->second.Get();
    }
    // A clear writes every pixel unconditionally: no blending, no depth, no culling of the one triangle.
    nvrhi::GraphicsPipelineDesc desc = {};
    desc.VS = mClearVertex;
    desc.PS = mClearPixel;
    desc.primType = nvrhi::PrimitiveType::TriangleList;
    desc.renderState.rasterState.cullMode = nvrhi::RasterCullMode::None;
    desc.renderState.rasterState.scissorEnable = true;
    desc.renderState.depthStencilState = depth_state(false, false, nvrhi::ComparisonFunc::Always);
    desc.bindingLayouts.push_back(mLayouts->clear);
    nvrhi::FramebufferInfo info = {};
    info.addColorFormat(rhi::to_nvrhi_format(targetFormat));
    nvrhi::GraphicsPipelineHandle pipeline = mDevice->createGraphicsPipeline(desc, info);
    if (pipeline == nullptr) {
        return core::make_error(
          renderer_error::PIPELINE_CREATION_FAILED,
          "clear pipeline for {} was refused by the device",
          rhi::to_string(targetFormat)
        );
    }
    ++mPipelinesCreated;
    nvrhi::IGraphicsPipeline *raw = pipeline.Get();
    mClear.emplace(static_cast<u8>(targetFormat), std::move(pipeline));
    return raw;
}
