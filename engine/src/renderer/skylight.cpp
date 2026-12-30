#include "renderer/skylight.h"

#include "renderer/renderer_impl.h"
#include "renderer/shader_program_loader.h"

#include "conjure/renderer/light.h"
#include "conjure/renderer/renderer_error.h"

#include "conjure/core/error.h"

#include <algorithm>
#include <cmath>
#include <cstddef>

using namespace conjure;
using namespace conjure::renderer;

namespace {
    constexpr u32 SKY_WIDTH = 128;
    constexpr u32 SKY_HEIGHT = 128;
    constexpr u32 SKY_BEAM_WIDTH = 256;
    constexpr u32 SKY_BEAM_HEIGHT = 128;
    constexpr u32 SKY_MULTIPLE_SIZE = 32;
    constexpr u32 SKY_REFLECTION_SIZE = 128;
    constexpr std::array<graphics_variant, 3> SKY_FORWARD = {
      graphics_variant::FORWARD_OPAQUE, graphics_variant::FORWARD_MASKED, graphics_variant::FORWARD_BLEND
    };

    [[nodiscard]] core::result<nvrhi::ComputePipelineHandle> sky_compute(
      renderer_state &state, const char *name, nvrhi::IBindingLayout *layout
    ) {
        auto &library = *state.desc.shaders;
        auto &device = *state.device;
        CONJURE_TRY_ASSIGN(const shader_asset program, resolve_built_in_program(library, name));
        nvrhi::ComputePipelineDesc desc = {};
        CONJURE_TRY_ASSIGN(desc.CS, create_program_shader(device, library, program, nvrhi::ShaderType::Compute));
        desc.bindingLayouts.push_back(layout);
        nvrhi::ComputePipelineHandle pipeline = device.createComputePipeline(desc);
        if (pipeline == nullptr) {
            return core::make_error(renderer_error::PIPELINE_CREATION_FAILED, "cannot create {} pipeline", name);
        }
        return pipeline;
    }

    void dispatch_sky(
      renderer_state &state, nvrhi::IComputePipeline *pipeline, nvrhi::IBindingSet *set, u32 x, u32 y, u32 z
    ) {
        nvrhi::ComputeState compute = {};
        compute.pipeline = pipeline;
        compute.addBindingSet(set);
        state.commandList->setComputeState(compute);
        state.commandList->dispatch(x, y, z);
        ++state.stats.dispatches;
    }
}

core::result<void> skylight_resources::create_tables(renderer_state &state) {
    auto &device = *state.device;
    nvrhi::BufferDesc input = {};
    input.byteSize = sizeof(sky_parameters);
    input.structStride = sizeof(math::vec4);
    input.initialState = nvrhi::ResourceStates::ShaderResource;
    input.keepInitialState = true;
    input.debugName = "sky_settings";
    mParameters = device.createBuffer(input);

    if (!mParameters) {
        return core::make_error(renderer_error::PIPELINE_CREATION_FAILED, "cannot create Skylight parameters");
    }

    // The two air tables precede the view table. NVRHI tracks the UAV to SRV transitions
    // from the actual inputs of each dispatch. Publish the last set only once all three exist.
    const auto create = [&](
      sky_table &table,
      const char *program,
      u32 width,
      u32 height,
      nvrhi::ITexture *beam,
      nvrhi::ITexture *multiple
    ) -> core::result<void> {
        nvrhi::TextureDesc desc = {};
        desc.width = width;
        desc.height = height;
        desc.format = nvrhi::Format::RGBA16_FLOAT;
        desc.isShaderResource = true;
        desc.isUAV = true;
        desc.initialState = nvrhi::ResourceStates::ShaderResource;
        desc.keepInitialState = true;
        desc.debugName = program;
        table.texture = device.createTexture(desc);
        if (!table.texture) {
            return core::make_error(renderer_error::PIPELINE_CREATION_FAILED, "cannot create {} texture", program);
        }

        nvrhi::BindingLayoutDesc layout = {};
        layout.visibility = nvrhi::ShaderType::Compute;
        layout.registerSpaceIsDescriptorSet = true;
        nvrhi::BindingSetDesc set = {};
        layout.addItem(nvrhi::BindingLayoutItem::StructuredBuffer_SRV(2));
        set.addItem(nvrhi::BindingSetItem::StructuredBuffer_SRV(2, mParameters));
        if (beam != nullptr) {
            layout.addItem(nvrhi::BindingLayoutItem::Texture_SRV(0));
            set.addItem(nvrhi::BindingSetItem::Texture_SRV(0, beam));
        }
        if (multiple != nullptr) {
            layout.addItem(nvrhi::BindingLayoutItem::Texture_SRV(1));
            set.addItem(nvrhi::BindingSetItem::Texture_SRV(1, multiple));
            layout.addItem(nvrhi::BindingLayoutItem::Sampler(0));
            set.addItem(nvrhi::BindingSetItem::Sampler(0, state.linearClampSampler));
        }
        layout.addItem(nvrhi::BindingLayoutItem::Texture_UAV(0));
        set.addItem(nvrhi::BindingSetItem::Texture_UAV(0, table.texture));
        table.layout = device.createBindingLayout(layout);
        if (!table.layout) {
            return core::make_error(renderer_error::PIPELINE_CREATION_FAILED, "cannot create {} layout", program);
        }
        CONJURE_TRY_ASSIGN(table.pipeline, sky_compute(state, program, table.layout));
        table.bindings = device.createBindingSet(set, table.layout);
        if (!table.bindings) {
            return core::make_error(renderer_error::PIPELINE_CREATION_FAILED, "cannot bind {} resources", program);
        }
        return {};
    };
    CONJURE_TRY(create(mTransmission, "skylight_transmission", SKY_BEAM_WIDTH, SKY_BEAM_HEIGHT, nullptr, nullptr));
    CONJURE_TRY(create(
      mMultiple, "skylight_multiple", SKY_MULTIPLE_SIZE, SKY_MULTIPLE_SIZE, mTransmission.texture, nullptr
    ));
    return create(mTable, "skylight_table", SKY_WIDTH, SKY_HEIGHT, mTransmission.texture, mMultiple.texture);
}

core::result<void> skylight_resources::create_lighting(renderer_state &state) {
    auto &device = *state.device;
    nvrhi::BufferDesc buffer = {};
    buffer.byteSize = sizeof(gpu::view_constants::shCoefficients);
    buffer.structStride = sizeof(math::vec4);
    buffer.canHaveUAVs = true;
    buffer.initialState = nvrhi::ResourceStates::CopySource;
    buffer.keepInitialState = true;
    buffer.debugName = "sky_sh9";
    mCoefficients = device.createBuffer(buffer);

    nvrhi::TextureDesc cube = {};
    cube.width = SKY_REFLECTION_SIZE;
    cube.height = SKY_REFLECTION_SIZE;
    cube.arraySize = CUBEMAP_FACE_COUNT;
    cube.mipLevels = LEVELS;
    cube.dimension = nvrhi::TextureDimension::TextureCube;
    cube.format = nvrhi::Format::RGBA16_FLOAT;
    cube.isUAV = true;
    cube.isShaderResource = true;
    cube.initialState = nvrhi::ResourceStates::ShaderResource;
    cube.keepInitialState = true;
    cube.debugName = "sky_reflections";
    mReflections = device.createTexture(cube);

    nvrhi::BufferDesc constants = {};
    constants.byteSize = sizeof(gpu::view_constants);
    constants.isConstantBuffer = true;
    constants.initialState = nvrhi::ResourceStates::ConstantBuffer;
    constants.keepInitialState = true;
    constants.debugName = "sky_view";
    mConstants = device.createBuffer(constants);
    nvrhi::BindingLayoutDesc mesh = *state.layouts.meshView->getDesc();
    mesh.bindings.front() = nvrhi::BindingLayoutItem::ConstantBuffer(0);
    mForwardLayout = device.createBindingLayout(mesh);

    nvrhi::BindingLayoutDesc layout = {};
    layout.visibility = nvrhi::ShaderType::Compute;
    layout.registerSpaceIsDescriptorSet = true;
    layout.addItem(nvrhi::BindingLayoutItem::Texture_SRV(0));
    layout.addItem(nvrhi::BindingLayoutItem::StructuredBuffer_SRV(2));
    layout.addItem(nvrhi::BindingLayoutItem::Sampler(0));
    layout.addItem(nvrhi::BindingLayoutItem::StructuredBuffer_UAV(0));
    mDiffuseLayout = device.createBindingLayout(layout);
    layout.bindings.back() = nvrhi::BindingLayoutItem::Texture_UAV(0);
    mSpecularLayout = device.createBindingLayout(layout);
    if (!mCoefficients || !mReflections || !mConstants || !mForwardLayout || !mDiffuseLayout || !mSpecularLayout) {
        return core::make_error(renderer_error::PIPELINE_CREATION_FAILED, "cannot create Skylight lighting resources");
    }
    CONJURE_TRY_ASSIGN(mDiffusePipeline, sky_compute(state, "skylight_diffuse", mDiffuseLayout));
    CONJURE_TRY_ASSIGN(mSpecularPipeline, sky_compute(state, "skylight_specular", mSpecularLayout));

    nvrhi::BindingSetDesc set = {};
    set.addItem(nvrhi::BindingSetItem::Texture_SRV(0, mTable.texture));
    set.addItem(nvrhi::BindingSetItem::StructuredBuffer_SRV(2, mParameters));
    set.addItem(nvrhi::BindingSetItem::Sampler(0, state.linearClampSampler));
    set.addItem(nvrhi::BindingSetItem::StructuredBuffer_UAV(0, mCoefficients));
    mDiffuseSet = device.createBindingSet(set, mDiffuseLayout);
    if (!mDiffuseSet) {
        return core::make_error(renderer_error::PIPELINE_CREATION_FAILED, "cannot bind Skylight diffuse light");
    }
    for (u32 level = 0; level < LEVELS; ++level) {
        set.bindings.back() = nvrhi::BindingSetItem::Texture_UAV(
          0,
          mReflections,
          nvrhi::Format::UNKNOWN,
          nvrhi::TextureSubresourceSet(level, 1, 0, CUBEMAP_FACE_COUNT),
          nvrhi::TextureDimension::Texture2DArray
        );
        mSpecularSets[level] = device.createBindingSet(set, mSpecularLayout);
        if (!mSpecularSets[level]) {
            return core::make_error(
              renderer_error::PIPELINE_CREATION_FAILED, "cannot bind Skylight reflection level {}", level
            );
        }
    }
    return {};
}

core::result<void> skylight_resources::prepare_forward(renderer_state &state, u32 samples) {
    auto &variants = mForward[samples];
    for (usize i = 0; i < SKY_FORWARD.size(); ++i) {
        const auto variant = SKY_FORWARD[i];
        auto &states = variants[i];
        for (usize side = 0; side < states.size(); ++side) {
            if (states[side]) {
                continue;
            }
            auto *source = state.pipelines->graphics(variant, side == 1, samples, side == 2);
            if (!source) {
                // Mirrored pipelines are created only after the first mesh that needs them.
                continue;
            }
            auto desc = source->getDesc();
            desc.bindingLayouts[0] = mForwardLayout;
            const auto info = pipeline_cache::framebuffer_info(variant, samples);
            states[side] = state.device->createGraphicsPipeline(desc, info);
            if (!states[side]) {
                return core::make_error(
                  renderer_error::PIPELINE_CREATION_FAILED, "cannot create Skylight PBR pipeline"
                );
            }
        }
    }
    return {};
}

nvrhi::IGraphicsPipeline *skylight_resources::forward(
  graphics_variant variant, bool doubleSided, u32 samples, bool mirrored
) const noexcept {
    const usize mode = variant == graphics_variant::FORWARD_OPAQUE ? 0u :
      variant == graphics_variant::FORWARD_MASKED ? 1u : 2u;
    return mForward[samples][mode][doubleSided ? 1u : mirrored ? 2u : 0u];
}

core::result<void> skylight_resources::prepare(renderer_state &state) {
    if (!mTable.bindings) {
        CONJURE_TRY(create_tables(state));
    }
    if (!mSpecularSets.back()) {
        CONJURE_TRY(create_lighting(state));
    }
    const u32 samples = state.frameMsaaSampleCount;
    CONJURE_TRY(prepare_forward(state, samples));
    if (!mBackground[samples]) {
        auto &device = *state.device;
        auto &library = *state.desc.shaders;
        constexpr auto variant = graphics_variant::SKYBOX;
        nvrhi::GraphicsPipelineDesc desc = state.pipelines->graphics(variant, false, samples)->getDesc();
        CONJURE_TRY_ASSIGN(const shader_asset program, resolve_built_in_program(library, "skylight"));
        CONJURE_TRY_ASSIGN(desc.VS, create_program_shader(device, library, program, nvrhi::ShaderType::Vertex));
        CONJURE_TRY_ASSIGN(desc.PS, create_program_shader(device, library, program, nvrhi::ShaderType::Pixel));
        mBackground[samples] = device.createGraphicsPipeline(desc, pipeline_cache::framebuffer_info(variant, samples));
        if (!mBackground[samples]) {
            return core::make_error(renderer_error::PIPELINE_CREATION_FAILED, "cannot create Skylight background");
        }
    }
    return {};
}

void skylight_resources::update(renderer_state &state, const render_scene &scene) {
    const auto &sky = *scene.skylight;
    const auto &sun = scene.lights.front();
    const f32 horizon = math::radians(sky.horizonOffset);
    const f32 altitude = std::asin(std::clamp(-sun.direction.y, -1.0f, 1.0f)) - horizon;
    // Direct scene submissions bypass extraction. Match its minimum 0.01 degree diameter
    // so the disc shader never divides by the projected area of a zero-radius sun.
    constexpr f32 MIN_SUN_RADIUS = math::radians(0.01f * 0.5f);
    const f32 radius = std::isfinite(sun.sourceRadius) ? std::max(sun.sourceRadius, MIN_SUN_RADIUS) : MIN_SUN_RADIUS;
    const sky_parameters inputs = {
      math::vec4(-sun.direction, radius),
      math::vec4(skylight_incident_colour(sky) * sky.strength, altitude),
      math::vec4(sun.colour * sky.strength, static_cast<f32>(SKY_REFLECTION_SIZE)),
      math::vec4(sky.air, sky.haze, sky.ozone, sky.planetRadius),
      math::vec4(sky.groundColour, horizon),
      math::vec4(sky.nightColour * sky.nightStrength, last_level())
    };
    if (mReady) {
        bool same = true;
        for (usize i = 0; i < inputs.size(); ++i) {
            same = same && inputs[i] == mLast[i];
        }
        if (same) {
            return;
        }
    }
    state.commandList->writeBuffer(mParameters, inputs.data(), sizeof(inputs));
    // The horizon offset is a viewing angle. Only the first three lanes of the
    // ground row belong to the atmosphere. Turning the sun reuses both air tables.
    if (!mReady || inputs[3] != mLast[3] || sky.groundColour != math::vec3(mLast[4])) {
        dispatch_sky(
          state, mTransmission.pipeline, mTransmission.bindings, SKY_BEAM_WIDTH / 8, SKY_BEAM_HEIGHT / 8, 1
        );
        dispatch_sky(state, mMultiple.pipeline, mMultiple.bindings, SKY_MULTIPLE_SIZE, SKY_MULTIPLE_SIZE, 1);
    }
    dispatch_sky(state, mTable.pipeline, mTable.bindings, SKY_WIDTH / 8, SKY_HEIGHT / 8, 1);
    dispatch_sky(state, mDiffusePipeline, mDiffuseSet, 1, 1, 1);
    for (u32 level = 0; level < LEVELS; ++level) {
        const u32 groups = ((SKY_REFLECTION_SIZE >> level) + 7) / 8;
        dispatch_sky(state, mSpecularPipeline, mSpecularSets[level], groups, groups, CUBEMAP_FACE_COUNT);
    }
    mLast = inputs;
    mReady = true;
}

void skylight_resources::prepare_view(nvrhi::ICommandList &commands, const gpu::view_constants &view) const {
    // The normal view buffer is volatile and cannot be the destination of a GPU copy. Assemble
    // the same layout in a regular buffer with disjoint writes. Each view consumes it before
    // recording the next one, on the same queue. The coefficients never return to the CPU.
    constexpr usize BEGIN_SH = offsetof(gpu::view_constants, shCoefficients);
    constexpr usize END_SH = BEGIN_SH + sizeof(view.shCoefficients);
    const auto *bytes = reinterpret_cast<const std::byte *>(&view);
    commands.writeBuffer(mConstants, bytes, BEGIN_SH);
    commands.copyBuffer(mConstants, BEGIN_SH, mCoefficients, 0, sizeof(view.shCoefficients));
    commands.writeBuffer(mConstants, bytes + END_SH, sizeof(view) - END_SH, END_SH);
}
