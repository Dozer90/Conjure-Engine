#include "conjure/testing/doctest.h"

#include "conjure/testing/log_capture.h"
#include "conjure/testing/temp_directory.h"
#include "conjure/testing/test_environment.h"
#include "renderer_test_support.h"

#include "renderer/binding_layouts.h"
#include "renderer/pipeline_cache.h"
#include "renderer/shader_program_loader.h"

#include "conjure/renderer/limits.h"
#include "conjure/renderer/render_settings.h"
#include "conjure/renderer/renderer_error.h"
#include "conjure/renderer/shader_asset.h"

#include "conjure/core/error.h"
#include "conjure/core/types.h"
#include "conjure/rhi/backend.h"
#include "conjure/rhi/device.h"
#include "conjure/rhi/null_device_stats.h"
#include "conjure/rhi/shader_library.h"
#include "conjure/rhi/texture_format.h"

#include <nvrhi/nvrhi.h>

#include <algorithm>
#include <array>
#include <initializer_list>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// The pipeline cache, the shader program loader, the binding layouts and the binding set cache
// (docs/design/02_renderer.md R2, R7, R18, 6, 10 "test_pipeline_cache"). The cache uses the programs of
// shader_asset's built-in table, building the selection set on first request, blits per target format on demand
// outside frames, multisampled pipelines per MSAA sample count on demand outside frames (anti-aliasing
// design 2.2 decision 3, 3.3), a missing shader is reported with its key, and binding sets are reused.

using namespace conjure;
using namespace conjure::renderer;
using namespace conjure::testing;

namespace {

    /// <summary>
    /// The debug name the renderer gives the device shader of one program stage.
    /// </summary>
    [[nodiscard]] std::string stage_name(std::string_view name, std::string_view entry, std::string_view defines) {
        std::string text = std::string(name) + "." + std::string(entry);
        if (!defines.empty()) {
            text += "." + std::string(defines);
        }
        return text;
    }

    struct cache_fixture {
        std::unique_ptr<rhi::device> device = nullptr;
        std::unique_ptr<rhi::shader_library> shaders = nullptr;
        binding_layouts layouts = {};
        std::unique_ptr<pipeline_cache> pipelines = nullptr;

        cache_fixture() :
            cache_fixture(false) {}

        /// <summary>
        /// The cache on the validated null device, or on the WARP device when 'software' is set (a [gpu] case,
        /// after CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER)).
        /// </summary>
        explicit cache_fixture(bool software) {
            device = renderer_support::make_device(software);
            shaders = renderer_support::open_shaders(*device);
            core::result<binding_layouts> created = binding_layouts::create(*device->native_device());
            CONJURE_REQUIRE_OK(created);
            layouts = std::move(created).value();
            core::result<std::unique_ptr<pipeline_cache>> cache = pipeline_cache::create(
              *device->native_device(),
              *shaders,
              layouts
            );
            CONJURE_REQUIRE_OK(cache);
            pipelines = std::move(cache).value();
        }

        ~cache_fixture() {
            pipelines.reset();
            layouts = binding_layouts();
        }

        cache_fixture(const cache_fixture &) = delete;
        cache_fixture &operator=(const cache_fixture &) = delete;
    };

    /// <summary>
    /// The resources a binding set of the fullscreen layout needs besides its texture: the view constants, a
    /// structured buffer and a sampler, created on a device.
    /// </summary>
    struct fullscreen_resources {
        nvrhi::BufferHandle constants = nullptr;
        nvrhi::BufferHandle structured = nullptr;
        nvrhi::SamplerHandle sampler = nullptr;

        explicit fullscreen_resources(nvrhi::IDevice &device) {
            nvrhi::BufferDesc constantsDesc = {};
            constantsDesc.byteSize = 1024;
            constantsDesc.isConstantBuffer = true;
            constantsDesc.isVolatile = true;
            constantsDesc.maxVersions = 16;
            constantsDesc.debugName = "constants";
            constants = device.createBuffer(constantsDesc);
            // A structured view needs a buffer with a stride (NVRHI's validation layer refuses a constant buffer).
            nvrhi::BufferDesc structuredDesc = {};
            structuredDesc.byteSize = 256;
            structuredDesc.structStride = 16;
            structuredDesc.debugName = "structured";
            structured = device.createBuffer(structuredDesc);
            sampler = device.createSampler(nvrhi::SamplerDesc());
            REQUIRE(constants != nullptr);
            REQUIRE(structured != nullptr);
            REQUIRE(sampler != nullptr);
        }

        /// <summary>
        /// A full fullscreen-layout set reading 'texture' at t0 and t1.
        /// </summary>
        [[nodiscard]] nvrhi::BindingSetDesc describe(nvrhi::ITexture *texture) const {
            nvrhi::BindingSetDesc desc = {};
            desc.addItem(nvrhi::BindingSetItem::ConstantBuffer(0, constants));
            desc.addItem(nvrhi::BindingSetItem::PushConstants(1, 16));
            desc.addItem(nvrhi::BindingSetItem::Texture_SRV(0, texture));
            desc.addItem(nvrhi::BindingSetItem::Texture_SRV(1, texture));
            desc.addItem(nvrhi::BindingSetItem::StructuredBuffer_SRV(2, structured));
            desc.addItem(nvrhi::BindingSetItem::Sampler(0, sampler));
            desc.addItem(nvrhi::BindingSetItem::Sampler(1, sampler));
            return desc;
        }
    };
}

TEST_SUITE("renderer/pipeline_cache") {

    TEST_CASE("binding_layouts - create builds every layout of the design's register map") {
        std::unique_ptr<rhi::device> device = renderer_support::make_device();
        core::result<binding_layouts> created = binding_layouts::create(*device->native_device());
        CONJURE_REQUIRE_OK(created);
        const binding_layouts &layouts = created.value();
        CHECK(layouts.meshView != nullptr);
        CHECK(layouts.material != nullptr);
        CHECK(layouts.fullscreen != nullptr);
        CHECK(layouts.lightCull != nullptr);
        CHECK(layouts.ssaoGtao != nullptr);
        CHECK(layouts.ssao != nullptr);
        CHECK(layouts.exposureHistogram != nullptr);
        CHECK(layouts.exposureAdapt != nullptr);
        CHECK(layouts.bloom != nullptr);
        CHECK(layouts.imgui != nullptr);
        REQUIRE(layouts.clear != nullptr);
        // The clear's layout holds the 16-byte push constant block at b1 and nothing else.
        REQUIRE(layouts.clear->getDesc()->bindings.size() == 1);
        CHECK(layouts.clear->getDesc()->bindings[0].type == nvrhi::ResourceType::PushConstants);
        CHECK(layouts.clear->getDesc()->bindings[0].slot == 1);
        CHECK(layouts.clear->getDesc()->bindings[0].size == 16);
        CHECK(layouts.msaaResolve != nullptr);
        CHECK(layouts.meshView->getDesc()->registerSpaceIsDescriptorSet);
        CHECK(layouts.material->getDesc()->registerSpace == 1);
        CHECK(layouts.meshView->getDesc()->registerSpace == 0);
        // The mesh view set carries the volatile CB at b0 and the 16 byte push constants at b1.
        bool sawConstants = false;
        bool sawPush = false;
        for (const nvrhi::BindingLayoutItem &item : layouts.meshView->getDesc()->bindings) {
            sawConstants = sawConstants || (item.type == nvrhi::ResourceType::VolatileConstantBuffer && item.slot == 0);
            sawPush = sawPush || (item.type == nvrhi::ResourceType::PushConstants && item.slot == 1 && item.size == 16);
        }
        CHECK(sawConstants);
        CHECK(sawPush);
        CHECK(device->null_stats()->bindingLayoutsCreated == 12);
    }

    TEST_CASE("binding_layouts - the MSAA HDR resolve layout matches the registers of msaa_hdr_resolve.hlsl") {
        // b0 view constants, b1 push constants, t0 the multisampled HDR, t1 the exposure state, u0 the HDR.
        std::unique_ptr<rhi::device> device = renderer_support::make_device();
        core::result<binding_layouts> created = binding_layouts::create(*device->native_device());
        CONJURE_REQUIRE_OK(created);
        const nvrhi::BindingLayoutDesc *desc = created.value().msaaResolve->getDesc();
        REQUIRE(desc != nullptr);
        CHECK(desc->visibility == nvrhi::ShaderType::Compute);
        CHECK(desc->registerSpace == 0);
        CHECK(desc->registerSpaceIsDescriptorSet);
        struct expected_item {
            nvrhi::ResourceType type = nvrhi::ResourceType::None;
            u32 slot = 0;
        };
        const std::array<expected_item, 5> expected = {{
          {nvrhi::ResourceType::VolatileConstantBuffer, 0},
          {nvrhi::ResourceType::PushConstants, 1},
          {nvrhi::ResourceType::Texture_SRV, 0},
          {nvrhi::ResourceType::StructuredBuffer_SRV, 1},
          {nvrhi::ResourceType::Texture_UAV, 0},
        }};
        REQUIRE(desc->bindings.size() == expected.size());
        for (usize index = 0; index < expected.size(); ++index) {
            CAPTURE(index);
            CHECK(desc->bindings[index].type == expected[index].type);
            CHECK(desc->bindings[index].slot == expected[index].slot);
        }
        CHECK(desc->bindings[1].size == 16);
    }

    TEST_CASE("pipeline_cache - mirrored mesh winding is lazy and shares single-sample shadows under MSAA") {
        cache_fixture fixture = {};
        pipeline_cache &cache = *fixture.pipelines;
        CONJURE_REQUIRE_OK(cache.ensure_selection());
        CONJURE_REQUIRE_OK(cache.ensure_sample_count(4));
        const u32 before = cache.pipeline_count();
        CHECK(cache.graphics(graphics_variant::FORWARD_OPAQUE, false, 4, true) == nullptr);
        CONJURE_REQUIRE_OK(cache.ensure_mirrored(4));
        CHECK(cache.pipeline_count() == before + 7);
        CHECK(cache.graphics(graphics_variant::FORWARD_OPAQUE, false, 1, true) == nullptr);
        CONJURE_REQUIRE_OK(cache.ensure_mirrored(1));
        CHECK(cache.pipeline_count() == before + 12);
        CONJURE_REQUIRE_OK(cache.ensure_mirrored(4));
        CHECK(cache.pipeline_count() == before + 12);
        for (const graphics_variant variant : {
               graphics_variant::SHADOW_DEPTH,
               graphics_variant::SHADOW_DEPTH_MASKED,
               graphics_variant::DEPTH_PREPASS,
               graphics_variant::DEPTH_PREPASS_MASKED,
               graphics_variant::FORWARD_OPAQUE,
               graphics_variant::FORWARD_MASKED,
               graphics_variant::FORWARD_BLEND
             }) {
            CAPTURE(to_string(variant));
            for (const u32 samples : {1u, 4u}) {
                const auto *normal = cache.graphics(variant, false, samples);
                const auto *mirror = cache.graphics(variant, false, samples, true);
                if (samples > 1 && !is_multisampled_variant(variant)) {
                    CHECK(mirror == nullptr);
                    continue;
                }
                REQUIRE(normal != nullptr);
                REQUIRE(mirror != nullptr);
                CHECK(normal->getDesc().renderState.rasterState.frontCounterClockwise);
                const auto &raster = mirror->getDesc().renderState.rasterState;
                CHECK_FALSE(raster.frontCounterClockwise);
                CHECK(raster.cullMode == nvrhi::RasterCullMode::Back);
                CHECK(raster.multisampleEnable == (samples > 1));
                CHECK(raster.depthBias == normal->getDesc().renderState.rasterState.depthBias);
                CHECK(cache.graphics(variant, true, samples, true) == cache.graphics(variant, true, samples));
            }
        }
        CHECK(cache.graphics(graphics_variant::SELECTION_MESH, false, 1, true) ==
          cache.graphics(graphics_variant::SELECTION_MESH));
    }

    TEST_CASE("pipeline_cache - a refused mirror set leaves no partial pipelines and permits retry") {
        log_capture logs = {};
        logs.allow_errors();
        cache_fixture fixture = {};
        pipeline_cache &cache = *fixture.pipelines;
        const u32 before = cache.pipeline_count();
        CONJURE_CHECK_ERROR(cache.ensure_mirrored(3), core::error_code::INVALID_ARGUMENT);
        CONJURE_CHECK_ERROR(cache.ensure_mirrored(4), core::error_code::INVALID_ARGUMENT);
        fixture.device->inject_null_fault(rhi::null_fault::GRAPHICS_PIPELINE, 3);
        CONJURE_CHECK_ERROR(cache.ensure_mirrored(1), renderer_error::PIPELINE_CREATION_FAILED);
        CHECK(cache.pipeline_count() == before);
        CHECK(cache.graphics(graphics_variant::SHADOW_DEPTH, false, 1, true) == nullptr);
        CONJURE_REQUIRE_OK(cache.ensure_mirrored(1));
        CHECK(cache.pipeline_count() == before + 7);
    }

    TEST_CASE("pipeline_cache - create defers only the Scene selection variants until requested") {
        cache_fixture fixture = {};
        CHECK(fixture.pipelines->pipeline_count() == pipeline_cache::expected_pipeline_count());
        // 17 graphics variants, the 7 mesh ones again double-sided, 10 compute variants.
        CHECK(pipeline_cache::expected_pipeline_count() == 17 + 7 + 10);
        CHECK(fixture.device->null_stats()->graphicsPipelinesCreated == 24);
        for (u8 index = 0; index < static_cast<u8>(graphics_variant::COUNT); ++index) {
            const graphics_variant variant = static_cast<graphics_variant>(index);
            CAPTURE(to_string(variant));
            const bool deferred = variant == graphics_variant::SELECTION_MESH ||
              variant == graphics_variant::SELECTION_SPRITE || variant == graphics_variant::SELECTION_EDGE;
            CHECK((fixture.pipelines->graphics(variant) == nullptr) == deferred);
            CHECK((fixture.pipelines->graphics(variant, true) == nullptr) == deferred);
        }

        const usize loaded = fixture.shaders->loaded_blob_count();
        CONJURE_REQUIRE_OK(fixture.pipelines->ensure_selection());
        CHECK(pipeline_cache::selection_pipeline_count() == 3);
        CHECK(fixture.pipelines->pipeline_count() == 20 + 7 + 10);
        // Two full programs and the sprite pixel shader. The sprite vertex shader is already loaded.
        CHECK(fixture.shaders->loaded_blob_count() == loaded + 5);
        const u32 shadersCreated = fixture.device->null_stats()->shadersCreated;
        CONJURE_REQUIRE_OK(fixture.pipelines->ensure_selection());
        CHECK(fixture.device->null_stats()->shadersCreated == shadersCreated);
        CHECK(fixture.pipelines->pipeline_count() == 20 + 7 + 10);
        for (u8 index = 0; index < static_cast<u8>(graphics_variant::COUNT); ++index) {
            const graphics_variant variant = static_cast<graphics_variant>(index);
            CAPTURE(to_string(variant));
            CHECK(fixture.pipelines->graphics(variant) != nullptr);
            if (is_mesh_variant(variant) && variant != graphics_variant::SELECTION_MESH) {
                CHECK(fixture.pipelines->graphics(variant, true) != nullptr);
                CHECK(fixture.pipelines->graphics(variant, true) != fixture.pipelines->graphics(variant, false));
                CHECK(
                  fixture.pipelines->graphics(
                    variant,
                    true
                  )->getDesc().renderState.rasterState.cullMode == nvrhi::RasterCullMode::None
                );
                CHECK(
                  fixture.pipelines->graphics(
                    variant,
                    false
                  )->getDesc().renderState.rasterState.cullMode == nvrhi::RasterCullMode::Back
                );
            } else {
                CHECK(fixture.pipelines->graphics(variant, true) == fixture.pipelines->graphics(variant, false));
            }
        }
        for (u8 index = 0; index < static_cast<u8>(compute_variant::COUNT); ++index) {
            const compute_variant variant = static_cast<compute_variant>(index);
            CAPTURE(to_string(variant));
            CHECK(fixture.pipelines->compute(variant) != nullptr);
        }
        CHECK(fixture.pipelines->graphics(graphics_variant::COUNT) == nullptr);
        CHECK(fixture.pipelines->compute(compute_variant::COUNT) == nullptr);
        const std::optional<rhi::null_device_stats> stats = fixture.device->null_stats();
        REQUIRE(stats.has_value());
        CHECK(stats->graphicsPipelinesCreated == 27);
        CHECK(stats->computePipelinesCreated == 10);
        // The mesh, position, sprite and debug layouts, and the game UI's (ui pipelines are built per target format,
        // not by create).
        CHECK(stats->inputLayoutsCreated == 5);
        // create builds no multisampled pipeline: only one sample exists until ensure_sample_count.
        CHECK(fixture.pipelines->has_sample_count(1));
        for (const u32 sampleCount : {2u, 4u, 8u}) {
            CAPTURE(sampleCount);
            CHECK_FALSE(fixture.pipelines->has_sample_count(sampleCount));
        }
        CHECK(std::string(to_string(graphics_variant::FORWARD_OPAQUE)) == "FORWARD_OPAQUE");
        CHECK(std::string(to_string(compute_variant::LIGHT_CULL)) == "LIGHT_CULL");
    }

    TEST_CASE("pipeline_cache - the Scene mask writes the nearest group and composites its edge in sRGB") {
        cache_fixture fixture = {};
        CONJURE_REQUIRE_OK(fixture.pipelines->ensure_selection());
        constexpr graphics_variant MESH = graphics_variant::SELECTION_MESH;
        constexpr graphics_variant SPRITE = graphics_variant::SELECTION_SPRITE;
        constexpr graphics_variant EDGE = graphics_variant::SELECTION_EDGE;
        CHECK(is_mesh_variant(MESH));
        CHECK_FALSE(is_mesh_variant(SPRITE));
        CHECK_FALSE(is_mesh_variant(EDGE));
        for (const graphics_variant variant : {MESH, SPRITE, EDGE}) {
            CAPTURE(to_string(variant));
            const core::result<shader_asset> program = pipeline_cache::program_of(variant);
            CONJURE_REQUIRE_OK(program);
            const nvrhi::IGraphicsPipeline &pipeline = CONJURE_REQUIRE_NOT_NULL(fixture.pipelines->graphics(variant));
            const nvrhi::GraphicsPipelineDesc &desc = pipeline.getDesc();
            const nvrhi::FramebufferInfo &info = pipeline.getFramebufferInfo();
            CHECK(info.sampleCount == 1);
            CHECK_FALSE(is_multisampled_variant(variant));
            CHECK_FALSE(desc.renderState.rasterState.multisampleEnable);
            CHECK(desc.renderState.rasterState.scissorEnable);
            REQUIRE(info.colorFormats.size() == 1);
            if (variant == EDGE) {
                CHECK(program.value().desc().name == "selection_edge");
                CHECK(info.colorFormats[0] == nvrhi::Format::SRGBA8_UNORM);
                CHECK(info.depthFormat == nvrhi::Format::UNKNOWN);
                CHECK_FALSE(desc.renderState.depthStencilState.depthTestEnable);
                CHECK_FALSE(desc.renderState.depthStencilState.depthWriteEnable);
                CHECK(desc.renderState.rasterState.cullMode == nvrhi::RasterCullMode::None);
                CHECK(desc.inputLayout == nullptr);
                REQUIRE(desc.bindingLayouts.size() == 1);
                CHECK(desc.bindingLayouts[0] == fixture.layouts.fullscreen);
                const nvrhi::BlendState::RenderTarget &blend = desc.renderState.blendState.targets[0];
                CHECK(blend.blendEnable);
                CHECK(blend.srcBlend == nvrhi::BlendFactor::One);
                CHECK(blend.destBlend == nvrhi::BlendFactor::InvSrcAlpha);
                CHECK(blend.srcBlendAlpha == nvrhi::BlendFactor::One);
                CHECK(blend.destBlendAlpha == nvrhi::BlendFactor::InvSrcAlpha);
                continue;
            }
            CHECK(info.colorFormats[0] == nvrhi::Format::R32_FLOAT);
            CHECK(info.depthFormat == nvrhi::Format::D32);
            CHECK(desc.renderState.depthStencilState.depthTestEnable);
            CHECK(desc.renderState.depthStencilState.depthWriteEnable == (variant == MESH));
            CHECK(desc.renderState.depthStencilState.depthFunc == nvrhi::ComparisonFunc::GreaterOrEqual);
            CHECK_FALSE(desc.renderState.blendState.targets[0].blendEnable);
            const graphics_variant source = variant == MESH ? graphics_variant::DEPTH_PREPASS
              : graphics_variant::WORLD_SPRITES;
            const nvrhi::IGraphicsPipeline &original = CONJURE_REQUIRE_NOT_NULL(fixture.pipelines->graphics(source));
            CHECK(desc.inputLayout == original.getDesc().inputLayout);
            if (variant == MESH) {
                CHECK(program.value().desc().name == "selection_mesh");
                CHECK(desc.renderState.rasterState.cullMode == nvrhi::RasterCullMode::None);
                REQUIRE(desc.bindingLayouts.size() == 2);
                CHECK(desc.bindingLayouts[0] == fixture.layouts.meshView);
                CHECK(desc.bindingLayouts[1] == fixture.layouts.material);
            } else {
                CHECK(program.value().desc().name == "sprite");
                CHECK(program.value().desc().pixelEntry == "ps_selection");
                CHECK(desc.VS == original.getDesc().VS);
                CHECK(desc.renderState.rasterState.cullMode == nvrhi::RasterCullMode::None);
                REQUIRE(desc.bindingLayouts.size() == 1);
                CHECK(desc.bindingLayouts[0] == fixture.layouts.fullscreen);
            }
        }
    }

    TEST_CASE("pipeline_cache - a refused Scene outline keeps no partial mask and a retry builds all") {
        log_capture logs = {};
        logs.allow_errors();
        cache_fixture fixture = {};
        const u32 before = fixture.pipelines->pipeline_count();
        // Both masks have succeeded when the edge is refused.
        fixture.device->inject_null_fault(rhi::null_fault::GRAPHICS_PIPELINE, 2);
        const core::result<void> refused = fixture.pipelines->ensure_selection();
        CONJURE_CHECK_ERROR(refused, renderer_error::PIPELINE_CREATION_FAILED);
        CHECK(fixture.pipelines->pipeline_count() == before);
        CHECK(fixture.pipelines->graphics(graphics_variant::SELECTION_MESH) == nullptr);
        CHECK(fixture.pipelines->graphics(graphics_variant::SELECTION_MESH, true) == nullptr);
        CHECK(fixture.pipelines->graphics(graphics_variant::SELECTION_SPRITE) == nullptr);
        CHECK(fixture.pipelines->graphics(graphics_variant::SELECTION_EDGE) == nullptr);
        CHECK(fixture.pipelines->graphics(graphics_variant::FORWARD_OPAQUE) != nullptr);
        CONJURE_REQUIRE_OK(fixture.pipelines->ensure_selection());
        CHECK(fixture.pipelines->pipeline_count() == before + pipeline_cache::selection_pipeline_count());
        CHECK(fixture.pipelines->graphics(graphics_variant::SELECTION_EDGE) != nullptr);
    }

    TEST_CASE("pipeline_cache - the mesh and post pipelines carry the reverse-Z and blend states the design fixes") {
        cache_fixture fixture = {};
        const nvrhi::GraphicsPipelineDesc &prepass = fixture.pipelines->graphics(
          graphics_variant::DEPTH_PREPASS
        )->getDesc();
        CHECK(prepass.renderState.depthStencilState.depthTestEnable);
        CHECK(prepass.renderState.depthStencilState.depthWriteEnable);
        CHECK(prepass.renderState.depthStencilState.depthFunc == nvrhi::ComparisonFunc::GreaterOrEqual);
        const nvrhi::GraphicsPipelineDesc &forward = fixture.pipelines->graphics(
          graphics_variant::FORWARD_OPAQUE
        )->getDesc();
        CHECK(forward.renderState.depthStencilState.depthTestEnable);
        CHECK_FALSE(forward.renderState.depthStencilState.depthWriteEnable);
        CHECK(forward.renderState.depthStencilState.depthFunc == nvrhi::ComparisonFunc::Equal);
        CHECK_FALSE(forward.renderState.blendState.targets[0].blendEnable);
        const nvrhi::GraphicsPipelineDesc &blend = fixture.pipelines->graphics(
          graphics_variant::FORWARD_BLEND
        )->getDesc();
        CHECK(blend.renderState.blendState.targets[0].blendEnable);
        CHECK(blend.renderState.depthStencilState.depthFunc == nvrhi::ComparisonFunc::GreaterOrEqual);
        CHECK_FALSE(blend.renderState.depthStencilState.depthWriteEnable);
        const nvrhi::GraphicsPipelineDesc &shadow = fixture.pipelines->graphics(
          graphics_variant::SHADOW_DEPTH
        )->getDesc();
        CHECK(shadow.PS == nullptr);
        CHECK(shadow.renderState.depthStencilState.depthFunc == nvrhi::ComparisonFunc::GreaterOrEqual);
        CHECK(fixture.pipelines->graphics(graphics_variant::SHADOW_DEPTH_MASKED)->getDesc().PS != nullptr);
        const nvrhi::GraphicsPipelineDesc &skybox = fixture.pipelines->graphics(graphics_variant::SKYBOX)->getDesc();
        CHECK(skybox.renderState.depthStencilState.depthTestEnable);
        CHECK_FALSE(skybox.renderState.depthStencilState.depthWriteEnable);
        const nvrhi::GraphicsPipelineDesc &tonemap = fixture.pipelines->graphics(graphics_variant::TONEMAP)->getDesc();
        CHECK_FALSE(tonemap.renderState.depthStencilState.depthTestEnable);
        CHECK(tonemap.inputLayout == nullptr);
        const nvrhi::GraphicsPipelineDesc &overlay = fixture.pipelines->graphics(
          graphics_variant::DEBUG_OVERLAY
        )->getDesc();
        CHECK_FALSE(overlay.renderState.depthStencilState.depthTestEnable);
        CHECK(overlay.primType == nvrhi::PrimitiveType::LineList);
        CHECK(
          fixture.pipelines->graphics(
            graphics_variant::DEBUG_DEPTH_TESTED
          )->getDesc().renderState.depthStencilState.depthTestEnable
        );
        // Framebuffer formats per variant.
        const nvrhi::FramebufferInfo forwardInfo = pipeline_cache::framebuffer_info(graphics_variant::FORWARD_OPAQUE);
        CHECK(forwardInfo.colorFormats.size() == 1);
        CHECK(forwardInfo.colorFormats[0] == nvrhi::Format::RGBA16_FLOAT);
        CHECK(forwardInfo.depthFormat == nvrhi::Format::D32);
        const nvrhi::FramebufferInfo shadowInfo = pipeline_cache::framebuffer_info(graphics_variant::SHADOW_DEPTH);
        CHECK(shadowInfo.colorFormats.empty());
        CHECK(shadowInfo.depthFormat == nvrhi::Format::D32);
        const nvrhi::FramebufferInfo tonemapInfo = pipeline_cache::framebuffer_info(graphics_variant::TONEMAP);
        CHECK(tonemapInfo.colorFormats.size() == 1);
        CHECK(tonemapInfo.colorFormats[0] == nvrhi::Format::SRGBA8_UNORM);
        CHECK(tonemapInfo.depthFormat == nvrhi::Format::UNKNOWN);
        const nvrhi::FramebufferInfo lutInfo = pipeline_cache::framebuffer_info(graphics_variant::BRDF_LUT);
        CHECK(lutInfo.colorFormats[0] == nvrhi::Format::RG16_FLOAT);
    }

    TEST_CASE("pipeline_cache - blit pipelines are created once per target format on request") {
        cache_fixture fixture = {};
        const u32 before = fixture.pipelines->pipeline_count();
        CHECK_FALSE(fixture.pipelines->has_blit(rhi::texture_format::RGBA8_UNORM));
        core::result<nvrhi::IGraphicsPipeline *> first = fixture.pipelines->blit(rhi::texture_format::RGBA8_UNORM);
        CONJURE_REQUIRE_OK(first);
        CHECK(first.value() != nullptr);
        CHECK(fixture.pipelines->has_blit(rhi::texture_format::RGBA8_UNORM));
        CHECK(fixture.pipelines->pipeline_count() == before + 1);
        core::result<nvrhi::IGraphicsPipeline *> again = fixture.pipelines->blit(rhi::texture_format::RGBA8_UNORM);
        CONJURE_REQUIRE_OK(again);
        CHECK(again.value() == first.value());
        CHECK(fixture.pipelines->pipeline_count() == before + 1);
        core::result<nvrhi::IGraphicsPipeline *> other = fixture.pipelines->blit(rhi::texture_format::RGBA16_FLOAT);
        CONJURE_REQUIRE_OK(other);
        CHECK(other.value() != first.value());
        CHECK(fixture.pipelines->pipeline_count() == before + 2);
        CHECK(other.value()->getFramebufferInfo().colorFormats[0] == nvrhi::Format::RGBA16_FLOAT);
        CHECK_FALSE(other.value()->getDesc().renderState.depthStencilState.depthTestEnable);
        CONJURE_CHECK_OK(fixture.pipelines->blit(rhi::texture_format::BGRA8_SRGB));
        CONJURE_CHECK_OK(fixture.pipelines->blit(rhi::texture_format::R11G11B10_FLOAT));
        CHECK(fixture.pipelines->pipeline_count() == before + 4);
    }

    TEST_CASE("pipeline_cache - only the blit into an RGBA8_UNORM target encodes sRGB in its pixel shader") {
        // Code sweep F400 option B: every swapchain is RGBA8_UNORM, which stores display values the
        // hardware does not encode, so its blit runs the ENCODE_SRGB=1 permutation. Every other target either
        // encodes in hardware (*_SRGB) or holds linear values (float) and takes the sample as it is.
        cache_fixture fixture = {};
        const auto pixelShaderName = [&](rhi::texture_format format) -> std::string {
            core::result<nvrhi::IGraphicsPipeline *> pipeline = fixture.pipelines->blit(format);
            REQUIRE(pipeline.has_value());
            REQUIRE(pipeline.value()->getDesc().PS != nullptr);
            return pipeline.value()->getDesc().PS->getDesc().debugName;
        };
        CHECK(pixelShaderName(rhi::texture_format::RGBA8_UNORM).find("ENCODE_SRGB=1") != std::string::npos);
        CHECK(pixelShaderName(rhi::texture_format::RGBA8_SRGB).find("ENCODE_SRGB=0") != std::string::npos);
        CHECK(pixelShaderName(rhi::texture_format::BGRA8_SRGB).find("ENCODE_SRGB=0") != std::string::npos);
        CHECK(pixelShaderName(rhi::texture_format::RGBA16_FLOAT).find("ENCODE_SRGB=0") != std::string::npos);
        CHECK(pixelShaderName(rhi::texture_format::R11G11B10_FLOAT).find("ENCODE_SRGB=0") != std::string::npos);
        // The two permutations share the vertex shader and differ only in the pixel stage.
        const nvrhi::IGraphicsPipeline *encoding = fixture.pipelines->blit(rhi::texture_format::RGBA8_UNORM).value();
        const nvrhi::IGraphicsPipeline *plain = fixture.pipelines->blit(rhi::texture_format::RGBA8_SRGB).value();
        CHECK(encoding->getDesc().VS == plain->getDesc().VS);
        CHECK(encoding->getDesc().PS != plain->getDesc().PS);
        CHECK(encoding->getFramebufferInfo().colorFormats[0] == nvrhi::Format::RGBA8_UNORM);
    }

    TEST_CASE("pipeline_cache - a missing shader fails creation with SHADER_NOT_FOUND naming the key") {
        temp_directory directory("pipeline_shaders");
        std::unique_ptr<rhi::device> device = renderer_support::make_device();
        std::unique_ptr<rhi::shader_library> empty = renderer_support::open_written_shaders(*device, directory);
        core::result<binding_layouts> layouts = binding_layouts::create(*device->native_device());
        CONJURE_REQUIRE_OK(layouts);
        const core::result<std::unique_ptr<pipeline_cache>> created = pipeline_cache::create(
          *device->native_device(),
          *empty,
          layouts.value()
        );
        CONJURE_CHECK_ERROR(created, renderer_error::SHADER_NOT_FOUND);
        const std::string message = created.get_error().message();
        CHECK(message.find("shader 'forward_pbr'") != std::string::npos);
        CHECK(message.find("entry 'vs_main'") != std::string::npos);
        CHECK(message.find("defines ''") != std::string::npos);
        CHECK(device->null_stats()->graphicsPipelinesCreated == 0);
    }

    TEST_CASE("pipeline_cache - every graphics and compute variant resolves to a built-in program it is created from") {
        cache_fixture fixture = {};
        CONJURE_REQUIRE_OK(fixture.pipelines->ensure_selection());
        for (u8 index = 0; index < static_cast<u8>(graphics_variant::COUNT); ++index) {
            const graphics_variant variant = static_cast<graphics_variant>(index);
            CAPTURE(to_string(variant));
            const core::result<shader_asset> program = pipeline_cache::program_of(variant);
            CONJURE_REQUIRE_OK(program);
            const shader_program_desc &desc = program.value().desc();
            CHECK_FALSE(desc.vertexEntry.empty());
            CHECK(desc.computeEntry.empty());
            // The unmasked shadow pass is the one depth-only program.
            CHECK(desc.pixelEntry.empty() == (variant == graphics_variant::SHADOW_DEPTH));
            CONJURE_CHECK_OK(program.value().validate(*fixture.shaders));
            // Both cull modes of the pipeline carry exactly that program's stages.
            for (const bool doubleSided : {false, true}) {
                CAPTURE(doubleSided);
                const nvrhi::GraphicsPipelineDesc &pipeline = fixture.pipelines->graphics(
                  variant,
                  doubleSided
                )->getDesc();
                REQUIRE(pipeline.VS != nullptr);
                CHECK(pipeline.VS->getDesc().shaderType == nvrhi::ShaderType::Vertex);
                CHECK(pipeline.VS->getDesc().debugName == stage_name(desc.name, desc.vertexEntry, desc.vertexDefines));
                CHECK((pipeline.PS == nullptr) == desc.pixelEntry.empty());
                if (pipeline.PS != nullptr) {
                    CHECK(pipeline.PS->getDesc().shaderType == nvrhi::ShaderType::Pixel);
                    CHECK(
                      pipeline.PS->getDesc().debugName == stage_name(desc.name, desc.pixelEntry, desc.pixelDefines)
                    );
                }
            }
        }
        for (u8 index = 0; index < static_cast<u8>(compute_variant::COUNT); ++index) {
            const compute_variant variant = static_cast<compute_variant>(index);
            CAPTURE(to_string(variant));
            const core::result<shader_asset> program = pipeline_cache::program_of(variant);
            CONJURE_REQUIRE_OK(program);
            const shader_program_desc &desc = program.value().desc();
            CHECK_FALSE(desc.computeEntry.empty());
            CHECK(desc.vertexEntry.empty());
            CHECK(desc.pixelEntry.empty());
            CONJURE_CHECK_OK(program.value().validate(*fixture.shaders));
            const nvrhi::ComputePipelineDesc &pipeline = fixture.pipelines->compute(variant)->getDesc();
            REQUIRE(pipeline.CS != nullptr);
            CHECK(pipeline.CS->getDesc().shaderType == nvrhi::ShaderType::Compute);
            CHECK(pipeline.CS->getDesc().debugName == stage_name(desc.name, desc.computeEntry, ""));
        }
        // COUNT is no variant: it has no program.
        CONJURE_CHECK_ERROR(pipeline_cache::program_of(graphics_variant::COUNT), core::error_code::NOT_FOUND);
        CONJURE_CHECK_ERROR(pipeline_cache::program_of(compute_variant::COUNT), core::error_code::NOT_FOUND);
    }

    TEST_CASE("pipeline_cache - the blit pipelines are created from the blit programs of the built-in table") {
        // Code sweep F400 option B: an RGBA8_UNORM target takes the encoding blit (ENCODE_SRGB=1), every other
        // target the plain one. Both share the plain program's vertex stage.
        cache_fixture fixture = {};
        const core::result<shader_asset> plainProgram = pipeline_cache::blit_program();
        CONJURE_REQUIRE_OK(plainProgram);
        const core::result<shader_asset> encodingProgram = pipeline_cache::encoding_blit_program();
        CONJURE_REQUIRE_OK(encodingProgram);
        const shader_program_desc &plain = plainProgram.value().desc();
        const shader_program_desc &encoding = encodingProgram.value().desc();
        CHECK(plain.name == "blit");
        CHECK(encoding.name == "blit");
        const std::array<std::pair<rhi::texture_format, const shader_program_desc *>, 2> blits = {{
          {rhi::texture_format::RGBA8_SRGB, &plain},
          {rhi::texture_format::RGBA8_UNORM, &encoding},
        }};
        for (const auto &[format, program] : blits) {
            CAPTURE(rhi::to_string(format));
            core::result<nvrhi::IGraphicsPipeline *> blit = fixture.pipelines->blit(format);
            CONJURE_REQUIRE_OK(blit);
            const nvrhi::GraphicsPipelineDesc &pipeline = blit.value()->getDesc();
            REQUIRE(pipeline.VS != nullptr);
            REQUIRE(pipeline.PS != nullptr);
            CHECK(pipeline.VS->getDesc().debugName == stage_name(plain.name, plain.vertexEntry, plain.vertexDefines));
            CHECK(
              pipeline.PS->getDesc().debugName == stage_name(program->name, program->pixelEntry, program->pixelDefines)
            );
        }
    }

    TEST_CASE("pipeline_cache - the clear pipelines are created from the clear program of the built-in table") {
        cache_fixture fixture = {};
        const core::result<shader_asset> program = pipeline_cache::clear_program();
        CONJURE_REQUIRE_OK(program);
        const shader_program_desc &desc = program.value().desc();
        CHECK(desc.name == "clear");
        core::result<nvrhi::IGraphicsPipeline *> clear = fixture.pipelines->clear(rhi::texture_format::RGBA8_UNORM);
        CONJURE_REQUIRE_OK(clear);
        const nvrhi::GraphicsPipelineDesc &pipeline = clear.value()->getDesc();
        REQUIRE(pipeline.VS != nullptr);
        REQUIRE(pipeline.PS != nullptr);
        CHECK(pipeline.VS->getDesc().debugName == stage_name(desc.name, desc.vertexEntry, desc.vertexDefines));
        CHECK(pipeline.PS->getDesc().debugName == stage_name(desc.name, desc.pixelEntry, desc.pixelDefines));
    }

    TEST_CASE(
      "pipeline_cache - the variants, the blits, the clear, the ImGui backend, the game UI, and the sky use every "
      "built-in program"
    ) {
        // The table lists what the renderer loads: every entry is the program of a variant, one of the two blits,
        // the back-buffer clear, the game UI's (the cache resolves it by name for its ui pipelines), the one
        // program imgui_renderer.cpp resolves by name in editor builds, or one of the six that skylight.cpp
        // resolves by name for the sky and the light it gives. The
        // anti-aliasing programs are the programs of the DEPTH_RESOLVE and FXAA graphics variants and of the
        // LIGHT_CULL_MSAA and MSAA_HDR_RESOLVE compute variants.
        std::vector<shader_program_desc> used = {};
        for (u8 index = 0; index < static_cast<u8>(graphics_variant::COUNT); ++index) {
            const graphics_variant variant = static_cast<graphics_variant>(index);
            CAPTURE(to_string(variant));
            const core::result<shader_asset> program = pipeline_cache::program_of(variant);
            CONJURE_REQUIRE_OK(program);
            used.push_back(program.value().desc());
        }
        for (u8 index = 0; index < static_cast<u8>(compute_variant::COUNT); ++index) {
            const compute_variant variant = static_cast<compute_variant>(index);
            CAPTURE(to_string(variant));
            const core::result<shader_asset> program = pipeline_cache::program_of(variant);
            CONJURE_REQUIRE_OK(program);
            used.push_back(program.value().desc());
        }
        const std::array<core::result<shader_asset>, 3> drawPrograms = {
          pipeline_cache::blit_program(), pipeline_cache::encoding_blit_program(), pipeline_cache::clear_program(),
        };
        for (const core::result<shader_asset> &program : drawPrograms) {
            CONJURE_REQUIRE_OK(program);
            used.push_back(program.value().desc());
        }
        const std::array<const char *, 8> byName = {
          "imgui",
          "ui",
          "skylight",
          "skylight_transmission",
          "skylight_multiple",
          "skylight_table",
          "skylight_diffuse",
          "skylight_specular",
        };
        for (const char *name : byName) {
            CAPTURE(name);
            const core::result<shader_asset> program = shader_asset::find_built_in(name);
            CONJURE_REQUIRE_OK(program);
            used.push_back(program.value().desc());
        }
        for (const shader_program_desc &program : shader_asset::built_in_programs()) {
            CAPTURE(program.name);
            CAPTURE(program.pixelDefines);
            CAPTURE(program.vertexDefines);
            CHECK(std::find(used.begin(), used.end(), program) != used.end());
        }
    }

    TEST_CASE("pipeline_cache - the anti-aliasing variants are created from the four anti-aliasing programs") {
        cache_fixture fixture = {};
        const core::result<shader_asset> depthResolve = pipeline_cache::program_of(graphics_variant::DEPTH_RESOLVE);
        const core::result<shader_asset> fxaa = pipeline_cache::program_of(graphics_variant::FXAA);
        const core::result<shader_asset> lightCull = pipeline_cache::program_of(compute_variant::LIGHT_CULL_MSAA);
        const core::result<shader_asset> hdrResolve = pipeline_cache::program_of(compute_variant::MSAA_HDR_RESOLVE);
        CONJURE_REQUIRE_OK(depthResolve);
        CONJURE_REQUIRE_OK(fxaa);
        CONJURE_REQUIRE_OK(lightCull);
        CONJURE_REQUIRE_OK(hdrResolve);
        CHECK(depthResolve.value().desc().name == "msaa_depth_resolve");
        CHECK(fxaa.value().desc().name == "fxaa");
        CHECK(lightCull.value().desc().name == "light_cull_msaa");
        CHECK(hdrResolve.value().desc().name == "msaa_hdr_resolve");
        CHECK(std::string(to_string(graphics_variant::DEPTH_RESOLVE)) == "DEPTH_RESOLVE");
        CHECK(std::string(to_string(graphics_variant::FXAA)) == "FXAA");
        CHECK(std::string(to_string(compute_variant::LIGHT_CULL_MSAA)) == "LIGHT_CULL_MSAA");
        CHECK(std::string(to_string(compute_variant::MSAA_HDR_RESOLVE)) == "MSAA_HDR_RESOLVE");

        // The depth resolve writes the depth its shader chose wherever it draws, into the prepass formats.
        const nvrhi::GraphicsPipelineDesc &resolve = fixture.pipelines->graphics(
          graphics_variant::DEPTH_RESOLVE
        )->getDesc();
        CHECK(resolve.renderState.depthStencilState.depthTestEnable);
        CHECK(resolve.renderState.depthStencilState.depthWriteEnable);
        CHECK(resolve.renderState.depthStencilState.depthFunc == nvrhi::ComparisonFunc::Always);
        CHECK(resolve.renderState.rasterState.cullMode == nvrhi::RasterCullMode::None);
        CHECK(resolve.inputLayout == nullptr);
        REQUIRE(resolve.bindingLayouts.size() == 1);
        CHECK(resolve.bindingLayouts[0] == fixture.layouts.fullscreen);
        const nvrhi::FramebufferInfo resolveInfo = pipeline_cache::framebuffer_info(graphics_variant::DEPTH_RESOLVE);
        REQUIRE(resolveInfo.colorFormats.size() == 1);
        CHECK(resolveInfo.colorFormats[0] == nvrhi::Format::RG16_SNORM);
        CHECK(resolveInfo.depthFormat == nvrhi::Format::D32);
        CHECK(resolveInfo.sampleCount == 1);

        // FXAA draws like tonemap: no depth, into the tonemap's sRGB format.
        const nvrhi::GraphicsPipelineDesc &filter = fixture.pipelines->graphics(graphics_variant::FXAA)->getDesc();
        CHECK_FALSE(filter.renderState.depthStencilState.depthTestEnable);
        CHECK_FALSE(filter.renderState.depthStencilState.depthWriteEnable);
        CHECK(filter.renderState.rasterState.cullMode == nvrhi::RasterCullMode::None);
        REQUIRE(filter.bindingLayouts.size() == 1);
        CHECK(filter.bindingLayouts[0] == fixture.layouts.fullscreen);
        const nvrhi::FramebufferInfo fxaaInfo = pipeline_cache::framebuffer_info(graphics_variant::FXAA);
        REQUIRE(fxaaInfo.colorFormats.size() == 1);
        CHECK(fxaaInfo.colorFormats[0] == nvrhi::Format::SRGBA8_UNORM);
        CHECK(fxaaInfo.depthFormat == nvrhi::Format::UNKNOWN);

        // The MSAA light cull shares the light cull's layout; the HDR resolve has its own.
        const pipeline_cache &pipelines = *fixture.pipelines;
        const nvrhi::ComputePipelineDesc &cull = pipelines.compute(compute_variant::LIGHT_CULL_MSAA)->getDesc();
        REQUIRE(cull.bindingLayouts.size() == 1);
        CHECK(cull.bindingLayouts[0] == fixture.layouts.lightCull);
        const nvrhi::ComputePipelineDesc &hdr = pipelines.compute(compute_variant::MSAA_HDR_RESOLVE)->getDesc();
        REQUIRE(hdr.bindingLayouts.size() == 1);
        CHECK(hdr.bindingLayouts[0] == fixture.layouts.msaaResolve);
    }

    TEST_CASE("pipeline_cache - additive particles test depth and preserve coverage alpha") {
        cache_fixture fixture = {};
        const auto *pipeline = fixture.pipelines->graphics(graphics_variant::WORLD_PARTICLES_ADDITIVE);
        REQUIRE(pipeline != nullptr);
        const auto &state = pipeline->getDesc().renderState;
        CHECK(state.depthStencilState.depthTestEnable);
        CHECK_FALSE(state.depthStencilState.depthWriteEnable);
        CHECK(state.depthStencilState.depthFunc == nvrhi::ComparisonFunc::GreaterOrEqual);
        const auto &blend = state.blendState.targets[0];
        CHECK(blend.blendEnable);
        CHECK(blend.srcBlend == nvrhi::BlendFactor::One);
        CHECK(blend.destBlend == nvrhi::BlendFactor::One);
        CHECK(blend.srcBlendAlpha == nvrhi::BlendFactor::Zero);
        CHECK(blend.destBlendAlpha == nvrhi::BlendFactor::One);
        const auto *alpha = fixture.pipelines->graphics(graphics_variant::WORLD_SPRITES);
        REQUIRE(alpha != nullptr);
        CHECK(alpha->getDesc().renderState.blendState.targets[0].destBlend == nvrhi::BlendFactor::InvSrcAlpha);
    }

    TEST_CASE("pipeline_cache - is_multisampled_variant names the variants that draw into the MSAA targets") {
        static_assert(pipeline_cache::multisampled_pipeline_count() == 15);
        const std::array<graphics_variant, 10> multisampled = {{
          graphics_variant::DEPTH_PREPASS,
          graphics_variant::DEPTH_PREPASS_MASKED,
          graphics_variant::FORWARD_OPAQUE,
          graphics_variant::FORWARD_MASKED,
          graphics_variant::FORWARD_BLEND,
          graphics_variant::SKYBOX,
          graphics_variant::WORLD_SPRITES,
          graphics_variant::WORLD_PARTICLES_ADDITIVE,
          graphics_variant::DEBUG_DEPTH_TESTED,
          graphics_variant::DEBUG_OVERLAY,
        }};
        u32 meshCount = 0;
        for (u8 index = 0; index < static_cast<u8>(graphics_variant::COUNT); ++index) {
            const graphics_variant variant = static_cast<graphics_variant>(index);
            CAPTURE(to_string(variant));
            const bool listed = std::find(multisampled.begin(), multisampled.end(), variant) != multisampled.end();
            CHECK(is_multisampled_variant(variant) == listed);
            if (listed && is_mesh_variant(variant)) {
                ++meshCount;
            }
        }
        CHECK_FALSE(is_multisampled_variant(graphics_variant::COUNT));
        CHECK(pipeline_cache::multisampled_pipeline_count() == multisampled.size() + meshCount);
        CHECK(meshCount == 5);
    }

    TEST_CASE("pipeline_cache - ensure_sample_count creates exactly the multisampled variants of one count") {
        cache_fixture fixture = {};
        const u32 before = fixture.pipelines->pipeline_count();
        const u32 devicePipelinesBefore = fixture.device->null_stats()->graphicsPipelinesCreated;
        for (const u32 sampleCount : {4u, 2u, 8u}) {
            CAPTURE(sampleCount);
            for (u8 index = 0; index < static_cast<u8>(graphics_variant::COUNT); ++index) {
                const graphics_variant variant = static_cast<graphics_variant>(index);
                CAPTURE(to_string(variant));
                CHECK(fixture.pipelines->graphics(variant, false, sampleCount) == nullptr);
                CHECK(fixture.pipelines->graphics(variant, true, sampleCount) == nullptr);
            }
            CHECK_FALSE(fixture.pipelines->has_sample_count(sampleCount));
            const u32 countBefore = fixture.pipelines->pipeline_count();

            CONJURE_REQUIRE_OK(fixture.pipelines->ensure_sample_count(sampleCount));
            CHECK(fixture.pipelines->has_sample_count(sampleCount));
            CHECK(fixture.pipelines->pipeline_count() == countBefore + pipeline_cache::multisampled_pipeline_count());

            for (u8 index = 0; index < static_cast<u8>(graphics_variant::COUNT); ++index) {
                const graphics_variant variant = static_cast<graphics_variant>(index);
                CAPTURE(to_string(variant));
                nvrhi::IGraphicsPipeline *backCulled = fixture.pipelines->graphics(variant, false, sampleCount);
                nvrhi::IGraphicsPipeline *doubleSided = fixture.pipelines->graphics(variant, true, sampleCount);
                if (!is_multisampled_variant(variant)) {
                    CHECK(backCulled == nullptr);
                    CHECK(doubleSided == nullptr);
                    continue;
                }
                REQUIRE(backCulled != nullptr);
                REQUIRE(doubleSided != nullptr);
                CHECK(backCulled != fixture.pipelines->graphics(variant));
                CHECK(backCulled->getFramebufferInfo().sampleCount == sampleCount);
                CHECK(backCulled->getFramebufferInfo() == pipeline_cache::framebuffer_info(variant, sampleCount));
                // The single-sample state with multisample rasterisation added, shaders shared.
                const nvrhi::GraphicsPipelineDesc &single = fixture.pipelines->graphics(variant)->getDesc();
                const nvrhi::GraphicsPipelineDesc &multi = backCulled->getDesc();
                CHECK(multi.renderState.rasterState.multisampleEnable);
                CHECK_FALSE(single.renderState.rasterState.multisampleEnable);
                CHECK(multi.VS == single.VS);
                CHECK(multi.PS == single.PS);
                CHECK(multi.inputLayout == single.inputLayout);
                CHECK(multi.primType == single.primType);
                const nvrhi::DepthStencilState &multiDepth = multi.renderState.depthStencilState;
                const nvrhi::DepthStencilState &singleDepth = single.renderState.depthStencilState;
                CHECK(multiDepth.depthTestEnable == singleDepth.depthTestEnable);
                CHECK(multiDepth.depthWriteEnable == singleDepth.depthWriteEnable);
                CHECK(multiDepth.depthFunc == singleDepth.depthFunc);
                CHECK(multi.renderState.blendState == single.renderState.blendState);
                CHECK(multi.renderState.rasterState.cullMode == single.renderState.rasterState.cullMode);
                if (is_mesh_variant(variant)) {
                    CHECK(doubleSided != backCulled);
                    CHECK(doubleSided->getDesc().renderState.rasterState.cullMode == nvrhi::RasterCullMode::None);
                    CHECK(doubleSided->getFramebufferInfo().sampleCount == sampleCount);
                } else {
                    CHECK(doubleSided == backCulled);
                }
            }

            // A second call for an existing count creates nothing.
            const u32 countAfter = fixture.pipelines->pipeline_count();
            CONJURE_REQUIRE_OK(fixture.pipelines->ensure_sample_count(sampleCount));
            CHECK(fixture.pipelines->pipeline_count() == countAfter);
        }
        CHECK(fixture.pipelines->pipeline_count() == before + 3 * pipeline_cache::multisampled_pipeline_count());
        CHECK(
          fixture.device->null_stats()->graphicsPipelinesCreated
            == devicePipelinesBefore + 3 * pipeline_cache::multisampled_pipeline_count()
        );
        // The single-sample pipelines are untouched.
        CHECK(fixture.pipelines->graphics(graphics_variant::FORWARD_OPAQUE)->getFramebufferInfo().sampleCount == 1);
    }

    TEST_CASE("pipeline_cache - a real device accepts the multisampled pipelines of every count it reports [gpu]") {
        // The null device accepts any pipeline and framebuffer pair; a driver checks the sample count against
        // the render target and depth formats and the multisample rasterisation of the line pipelines.
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER);
        log_capture logs = {};
        cache_fixture fixture(true);
        REQUIRE(fixture.device->backend() != rhi::graphics_backend::NULL_DEVICE);
        const u32 supported = fixture.device->capabilities().msaaSampleCounts;
        u32 exercised = 0;
        for (const u32 sampleCount : {2u, 4u, 8u}) {
            CAPTURE(sampleCount);
            if (effective_msaa_sample_count(sampleCount, supported) != sampleCount) {
                const std::string skipped = "the software adapter does not report " + std::to_string(sampleCount)
                  + " samples; that count is not exercised";
                MESSAGE(skipped);
                continue;
            }
            CONJURE_REQUIRE_OK(fixture.pipelines->ensure_sample_count(sampleCount));
            CHECK(fixture.pipelines->has_sample_count(sampleCount));
            for (u8 index = 0; index < static_cast<u8>(graphics_variant::COUNT); ++index) {
                const graphics_variant variant = static_cast<graphics_variant>(index);
                if (!is_multisampled_variant(variant)) {
                    continue;
                }
                CAPTURE(to_string(variant));
                nvrhi::IGraphicsPipeline *backCulled = fixture.pipelines->graphics(variant, false, sampleCount);
                nvrhi::IGraphicsPipeline *doubleSided = fixture.pipelines->graphics(variant, true, sampleCount);
                REQUIRE(backCulled != nullptr);
                REQUIRE(doubleSided != nullptr);
                CHECK(backCulled->getFramebufferInfo().sampleCount == sampleCount);
                CHECK(doubleSided->getFramebufferInfo().sampleCount == sampleCount);
            }
            ++exercised;
        }
        if (exercised == 0) {
            MESSAGE("the software adapter reports no MSAA sample count above 1; nothing was exercised");
        }
    }

    TEST_CASE("pipeline_cache - a ui pipeline is created once per display-referred format and refused for any other") {
        cache_fixture fixture = {};
        fixture.device->reset_null_stats();
        const u32 before = fixture.pipelines->pipeline_count();
        for (const rhi::texture_format format : {rhi::texture_format::RGBA8_SRGB, rhi::texture_format::RGBA16_FLOAT}) {
            CAPTURE(rhi::to_string(format));
            CONJURE_CHECK_ERROR(fixture.pipelines->ui(format), core::error_code::INVALID_ARGUMENT);
        }
        CHECK(fixture.pipelines->pipeline_count() == before);

        const core::result<nvrhi::IGraphicsPipeline *> unorm = fixture.pipelines->ui(rhi::texture_format::RGBA8_UNORM);
        const core::result<nvrhi::IGraphicsPipeline *> bgra = fixture.pipelines->ui(rhi::texture_format::BGRA8_UNORM);
        CONJURE_REQUIRE_OK(unorm);
        CONJURE_REQUIRE_OK(bgra);
        CHECK(unorm.value() != bgra.value());
        CHECK(fixture.pipelines->pipeline_count() == before + 2);
        // A second request for a format returns its pipeline and creates nothing.
        const core::result<nvrhi::IGraphicsPipeline *> again = fixture.pipelines->ui(rhi::texture_format::RGBA8_UNORM);
        CONJURE_REQUIRE_OK(again);
        CHECK(again.value() == unorm.value());
        CHECK(fixture.pipelines->pipeline_count() == before + 2);
        const std::optional<rhi::null_device_stats> stats = fixture.device->null_stats();
        REQUIRE(stats.has_value());
        CHECK(stats->graphicsPipelinesCreated == 2);

        // Premultiplied output over the target, a scissor, no depth, both windings (19_ui_system.md 13.3).
        const nvrhi::GraphicsPipelineDesc &desc = unorm.value()->getDesc();
        CHECK(desc.renderState.rasterState.scissorEnable);
        CHECK(desc.renderState.rasterState.cullMode == nvrhi::RasterCullMode::None);
        CHECK_FALSE(desc.renderState.depthStencilState.depthTestEnable);
        CHECK_FALSE(desc.renderState.depthStencilState.depthWriteEnable);
        const nvrhi::BlendState::RenderTarget &blend = desc.renderState.blendState.targets[0];
        CHECK(blend.blendEnable);
        CHECK(blend.srcBlend == nvrhi::BlendFactor::One);
        CHECK(blend.destBlend == nvrhi::BlendFactor::InvSrcAlpha);
        CHECK(blend.srcBlendAlpha == nvrhi::BlendFactor::One);
        CHECK(blend.destBlendAlpha == nvrhi::BlendFactor::InvSrcAlpha);
        REQUIRE(desc.VS != nullptr);
        REQUIRE(desc.PS != nullptr);
        CHECK(desc.VS->getDesc().debugName == stage_name("ui", "vs_main", ""));
        CHECK(desc.PS->getDesc().debugName == stage_name("ui", "ps_main", ""));
    }

    TEST_CASE("pipeline_cache - one sample always exists and counts other than 1, 2, 4 and 8 are refused") {
        cache_fixture fixture = {};
        const u32 before = fixture.pipelines->pipeline_count();
        CONJURE_CHECK_OK(fixture.pipelines->ensure_sample_count(1));
        CHECK(fixture.pipelines->pipeline_count() == before);
        CHECK(fixture.pipelines->has_sample_count(1));
        for (const u32 sampleCount : {0u, 3u, 5u, 6u, 16u, 0xFFFFFFFFu}) {
            CAPTURE(sampleCount);
            const core::result<void> refused = fixture.pipelines->ensure_sample_count(sampleCount);
            CONJURE_CHECK_ERROR(refused, core::error_code::INVALID_ARGUMENT);
            CHECK(refused.get_error().message().find(std::to_string(sampleCount)) != std::string::npos);
            CHECK_FALSE(fixture.pipelines->has_sample_count(sampleCount));
            CHECK(fixture.pipelines->graphics(graphics_variant::FORWARD_OPAQUE, false, sampleCount) == nullptr);
        }
        CHECK(fixture.pipelines->pipeline_count() == before);
        // A variant that never multisamples has no pipeline above one sample, even once the count exists.
        CONJURE_REQUIRE_OK(fixture.pipelines->ensure_sample_count(4));
        CHECK(fixture.pipelines->graphics(graphics_variant::TONEMAP, false, 4) == nullptr);
        CHECK(fixture.pipelines->graphics(graphics_variant::SHADOW_DEPTH, true, 4) == nullptr);
        CHECK(fixture.pipelines->graphics(graphics_variant::COUNT, false, 4) == nullptr);
        CHECK(fixture.pipelines->graphics(graphics_variant::TONEMAP, false, 1) != nullptr);
    }

    TEST_CASE("pipeline_cache - a refused multisampled pipeline keeps none of its count and a retry builds all") {
        log_capture logs = {};
        logs.allow_errors();
        cache_fixture fixture = {};
        CONJURE_REQUIRE_OK(fixture.pipelines->ensure_selection());
        const u32 before = fixture.pipelines->pipeline_count();
        // The sixth pipeline of the count: the prepass and masked prepass in both cull modes come first, then
        // FORWARD_OPAQUE back-face culled, so the refusal falls on FORWARD_OPAQUE double-sided, mid-count.
        fixture.device->inject_null_fault(rhi::null_fault::GRAPHICS_PIPELINE, 5);

        const core::result<void> refused = fixture.pipelines->ensure_sample_count(4);
        CONJURE_CHECK_ERROR(refused, renderer_error::PIPELINE_CREATION_FAILED);
        REQUIRE_FALSE(refused.has_value());
        const std::string &message = refused.get_error().message();
        CHECK(message.find(to_string(graphics_variant::FORWARD_OPAQUE)) != std::string::npos);
        CHECK(message.find("(double-sided)") != std::string::npos);
        CHECK(message.find("4 samples") != std::string::npos);
        CHECK(logs.contains(core::log_level::ERR, "null_fault::GRAPHICS_PIPELINE"));
        CHECK_FALSE(fixture.device->is_lost());

        // Nothing of the count was kept, the pipelines created before the refusal included.
        CHECK_FALSE(fixture.pipelines->has_sample_count(4));
        CHECK(fixture.pipelines->pipeline_count() == before);
        for (u8 index = 0; index < static_cast<u8>(graphics_variant::COUNT); ++index) {
            const graphics_variant variant = static_cast<graphics_variant>(index);
            CAPTURE(to_string(variant));
            CHECK(fixture.pipelines->graphics(variant, false, 4) == nullptr);
            CHECK(fixture.pipelines->graphics(variant, true, 4) == nullptr);
            CHECK(fixture.pipelines->graphics(variant, false, 1) != nullptr);
        }

        // The refusal disarmed the fault: the next call builds the whole count.
        CONJURE_REQUIRE_OK(fixture.pipelines->ensure_sample_count(4));
        CHECK(fixture.pipelines->has_sample_count(4));
        CHECK(fixture.pipelines->pipeline_count() == before + pipeline_cache::multisampled_pipeline_count());
        for (u8 index = 0; index < static_cast<u8>(graphics_variant::COUNT); ++index) {
            const graphics_variant variant = static_cast<graphics_variant>(index);
            CAPTURE(to_string(variant));
            const bool multisampled = is_multisampled_variant(variant);
            CHECK((fixture.pipelines->graphics(variant, false, 4) != nullptr) == multisampled);
            CHECK((fixture.pipelines->graphics(variant, true, 4) != nullptr) == multisampled);
        }
    }

    TEST_CASE("pipeline_cache - framebuffer_info carries the sample count it is given") {
        for (const u32 sampleCount : {1u, 2u, 4u, 8u}) {
            CAPTURE(sampleCount);
            const nvrhi::FramebufferInfo forward = pipeline_cache::framebuffer_info(
              graphics_variant::FORWARD_OPAQUE,
              sampleCount
            );
            CHECK(forward.sampleCount == sampleCount);
            REQUIRE(forward.colorFormats.size() == 1);
            CHECK(forward.colorFormats[0] == nvrhi::Format::RGBA16_FLOAT);
            CHECK(forward.depthFormat == nvrhi::Format::D32);
            const nvrhi::FramebufferInfo prepass = pipeline_cache::framebuffer_info(
              graphics_variant::DEPTH_PREPASS,
              sampleCount
            );
            CHECK(prepass.sampleCount == sampleCount);
            REQUIRE(prepass.colorFormats.size() == 1);
            CHECK(prepass.colorFormats[0] == nvrhi::Format::RG16_SNORM);
        }
        CHECK(pipeline_cache::framebuffer_info(graphics_variant::TONEMAP).sampleCount == 1);
    }

    TEST_CASE("binding_set_cache - a Scene mask binding follows the last request's eviction policy") {
        cache_fixture fixture = {};
        nvrhi::IDevice &native = *fixture.device->native_device();
        const fullscreen_resources resources(native);
        nvrhi::TextureDesc mask = {};
        mask.width = 8;
        mask.height = 8;
        mask.format = nvrhi::Format::R32_FLOAT;
        mask.isRenderTarget = true;
        nvrhi::TextureHandle texture = native.createTexture(mask);
        REQUIRE(texture != nullptr);
        const nvrhi::BindingSetDesc desc = resources.describe(texture);
        nvrhi::IBindingLayout *layout = fixture.layouts.fullscreen;
        binding_set_cache cache(native);
        nvrhi::IBindingSet *set = cache.get(layout, desc, true);
        REQUIRE(set != nullptr);
        SUBCASE("a new short-lived set") {
            cache.end_frame(TRANSIENT_MSAA_EVICTION_FRAMES);
            CHECK(cache.size() == 1);
            cache.end_frame(TRANSIENT_MSAA_EVICTION_FRAMES + 1);
            CHECK(cache.size() == 0);
        }
        SUBCASE("reuse switches windows without rebuilding the set") {
            cache.end_frame(1);
            CHECK(cache.get(layout, desc) == set);
            const u64 later = 2 + TRANSIENT_MSAA_EVICTION_FRAMES;
            cache.end_frame(later);
            CHECK(cache.size() == 1);
            CHECK(cache.get(layout, desc, true) == set);
            CHECK(cache.hits() == 2);
            CHECK(cache.misses() == 1);
            cache.end_frame(later + TRANSIENT_MSAA_EVICTION_FRAMES);
            CHECK(cache.size() == 1);
            cache.end_frame(later + TRANSIENT_MSAA_EVICTION_FRAMES + 1);
            CHECK(cache.size() == 0);
        }
    }

    TEST_CASE("regression - code sweep W3-AA-L3 a cached binding set does not hold a multisampled texture 120 frames") {
        // The transient pool releases an MSAA texture after TRANSIENT_MSAA_EVICTION_FRAMES unused frames, but a
        // binding set keeps its resources alive: on the 120-frame window every MSAA set of a resized view lived
        // on in the binding set cache. A set that binds a multisampled texture now leaves on the MSAA window.
        cache_fixture fixture = {};
        nvrhi::IDevice &native = *fixture.device->native_device();
        const fullscreen_resources resources(native);
        nvrhi::TextureDesc singleDesc = {};
        singleDesc.width = 8;
        singleDesc.height = 8;
        singleDesc.format = nvrhi::Format::RGBA16_FLOAT;
        singleDesc.isRenderTarget = true;
        singleDesc.debugName = "single";
        nvrhi::TextureDesc multiDesc = singleDesc;
        multiDesc.sampleCount = 4;
        multiDesc.dimension = nvrhi::TextureDimension::Texture2DMS;
        multiDesc.debugName = "multi";
        nvrhi::TextureHandle single = native.createTexture(singleDesc);
        nvrhi::TextureHandle multi = native.createTexture(multiDesc);
        REQUIRE(single != nullptr);
        REQUIRE(multi != nullptr);

        nvrhi::IBindingLayout *layout = fixture.layouts.fullscreen;
        binding_set_cache cache(native);
        REQUIRE(cache.get(layout, resources.describe(single)) != nullptr);
        REQUIRE(cache.get(layout, resources.describe(multi)) != nullptr);
        CHECK(cache.size() == 2);
        // get() stamps the frame of the last end_frame (0 here); the multisampled set stays while unused for
        // at most TRANSIENT_MSAA_EVICTION_FRAMES frames.
        cache.end_frame(TRANSIENT_MSAA_EVICTION_FRAMES);
        CHECK(cache.size() == 2);
        cache.end_frame(TRANSIENT_MSAA_EVICTION_FRAMES + 1);
        CHECK(cache.size() == 1);
        CHECK(cache.get(layout, resources.describe(single)) != nullptr);
        CHECK(cache.hits() == 1);
        // Using the multisampled set every frame keeps it, and the single-sample one keeps the long window.
        nvrhi::IBindingSet *kept = cache.get(layout, resources.describe(multi));
        REQUIRE(kept != nullptr);
        for (u64 frame = TRANSIENT_MSAA_EVICTION_FRAMES + 2; frame < 40; ++frame) {
            CAPTURE(frame);
            CHECK(cache.get(layout, resources.describe(multi)) == kept);
            cache.end_frame(frame);
        }
        CHECK(cache.size() == 2);
    }

    TEST_CASE("regression - code sweep F395 pipeline_cache checks a whole program before it creates its shaders") {
        // create() starts with the mesh input layout, which needs the vertex stage of forward_pbr. This
        // index carries that stage and nothing else, so a cache that named its blobs itself would create
        // the vertex shader and the layout and fail later, at the next blob it asked for. Going through
        // shader_asset, the program is refused whole at its missing pixel stage before anything exists.
        temp_directory directory("partial_pipeline_shaders");
        std::unique_ptr<rhi::device> device = renderer_support::make_device();
        const std::array<renderer_support::index_stage, 1> stages = {{{"forward_pbr", "vs_main", "vertex", ""}}};
        std::unique_ptr<rhi::shader_library> partial = renderer_support::open_written_shaders(
          *device,
          directory,
          stages
        );
        REQUIRE(partial->contains({"forward_pbr", "vs_main", ""}));
        core::result<binding_layouts> layouts = binding_layouts::create(*device->native_device());
        CONJURE_REQUIRE_OK(layouts);
        const core::result<std::unique_ptr<pipeline_cache>> created = pipeline_cache::create(
          *device->native_device(),
          *partial,
          layouts.value()
        );
        CONJURE_CHECK_ERROR(created, renderer_error::SHADER_NOT_FOUND);
        const std::string message = created.get_error().message();
        CHECK(message.find("shader 'forward_pbr'") != std::string::npos);
        CHECK(message.find("entry 'ps_main'") != std::string::npos);
        CHECK(message.find("defines 'ALPHA_MASK=0'") != std::string::npos);
        const std::optional<rhi::null_device_stats> stats = device->null_stats();
        REQUIRE(stats.has_value());
        CHECK(stats->shadersCreated == 0);
        CHECK(stats->inputLayoutsCreated == 0);
        CHECK(stats->graphicsPipelinesCreated == 0);
        CHECK(partial->loaded_blob_count() == 0);
    }

    TEST_CASE("shader_program_loader - resolve_built_in_program finds, validates and names what is missing") {
        temp_directory directory("loader_shaders");
        std::unique_ptr<rhi::device> device = renderer_support::make_device();
        const std::array<renderer_support::index_stage, 3> stages = {{
          {"sprite", "vs_main", "vertex", ""},
          {"sprite", "ps_main", "pixel", ""},
          {"shadow_depth", "vs_main", "vertex", "ALPHA_MASK=0"},
        }};
        std::unique_ptr<rhi::shader_library> written = renderer_support::open_written_shaders(
          *device,
          directory,
          stages
        );
        SUBCASE("a program whose stages the library carries is returned as the table lists it") {
            const core::result<shader_asset> sprite = resolve_built_in_program(*written, "sprite");
            CONJURE_REQUIRE_OK(sprite);
            const core::result<shader_asset> listed = shader_asset::find_built_in("sprite");
            CONJURE_REQUIRE_OK(listed);
            CHECK(sprite.value() == listed.value());
            // A depth-only program needs its vertex stage alone.
            const core::result<shader_asset> shadow = resolve_built_in_program(
              *written,
              "shadow_depth",
              "",
              "ALPHA_MASK=0"
            );
            CONJURE_REQUIRE_OK(shadow);
            CHECK(shadow.value().desc().pixelEntry.empty());
        }
        SUBCASE("a program the table does not list is SHADER_NOT_FOUND naming the program and its defines") {
            const core::result<shader_asset> unknown = resolve_built_in_program(
              *written,
              "sprite",
              "ALPHA_MASK=1",
              "TWO_SIDED=1"
            );
            CONJURE_CHECK_ERROR(unknown, renderer_error::SHADER_NOT_FOUND);
            const std::string message = unknown.get_error().message();
            CHECK(message.find("'sprite'") != std::string::npos);
            CHECK(message.find("'ALPHA_MASK=1'") != std::string::npos);
            CHECK(message.find("'TWO_SIDED=1'") != std::string::npos);
            CONJURE_CHECK_ERROR(resolve_built_in_program(*written, ""), renderer_error::SHADER_NOT_FOUND);
        }
        SUBCASE("a program with a stage the library lacks is SHADER_NOT_FOUND naming that stage's key") {
            const core::result<shader_asset> masked = resolve_built_in_program(
              *written,
              "shadow_depth",
              "ALPHA_MASK=1",
              "ALPHA_MASK=1"
            );
            CONJURE_CHECK_ERROR(masked, renderer_error::SHADER_NOT_FOUND);
            const std::string message = masked.get_error().message();
            CHECK(message.find("shader 'shadow_depth'") != std::string::npos);
            CHECK(message.find("entry 'vs_main'") != std::string::npos);
            CHECK(message.find("defines 'ALPHA_MASK=1'") != std::string::npos);
        }
        CHECK(written->loaded_blob_count() == 0);
        CHECK(device->null_stats()->shadersCreated == 0);
    }

    TEST_CASE("shader_program_loader - create_program_shader creates one stage and refuses what it cannot load") {
        temp_directory directory("loader_stage_shaders");
        std::unique_ptr<rhi::device> device = renderer_support::make_device();
        const std::array<renderer_support::index_stage, 4> stages = {{
          {"sprite", "vs_main", "vertex", ""},
          {"sprite", "ps_main", "pixel", "", false},
          {"shadow_depth", "vs_main", "vertex", "ALPHA_MASK=0"},
          {"light_cull", "cs_main", "compute", ""},
        }};
        std::unique_ptr<rhi::shader_library> written = renderer_support::open_written_shaders(
          *device,
          directory,
          stages
        );
        nvrhi::IDevice &native = *device->native_device();
        SUBCASE("a vertex stage with defines carries its entry and a debug name of name, entry and defines") {
            const core::result<shader_asset> shadow = resolve_built_in_program(
              *written,
              "shadow_depth",
              "",
              "ALPHA_MASK=0"
            );
            CONJURE_REQUIRE_OK(shadow);
            const core::result<nvrhi::ShaderHandle> vertex = create_program_shader(
              native,
              *written,
              shadow.value(),
              nvrhi::ShaderType::Vertex
            );
            CONJURE_REQUIRE_OK(vertex);
            REQUIRE(vertex.value() != nullptr);
            CHECK(vertex.value()->getDesc().shaderType == nvrhi::ShaderType::Vertex);
            CHECK(vertex.value()->getDesc().entryName == "vs_main");
            CHECK(vertex.value()->getDesc().debugName == "shadow_depth.vs_main.ALPHA_MASK=0");
            CHECK(device->null_stats()->shadersCreated == 1);
            CHECK(written->loaded_blob_count() == 1);
        }
        SUBCASE("a compute stage has no defines in its debug name") {
            const core::result<shader_asset> cull = resolve_built_in_program(*written, "light_cull");
            CONJURE_REQUIRE_OK(cull);
            const core::result<nvrhi::ShaderHandle> compute = create_program_shader(
              native,
              *written,
              cull.value(),
              nvrhi::ShaderType::Compute
            );
            CONJURE_REQUIRE_OK(compute);
            CHECK(compute.value()->getDesc().shaderType == nvrhi::ShaderType::Compute);
            CHECK(compute.value()->getDesc().debugName == "light_cull.cs_main");
        }
        SUBCASE("a stage the program does not have is SHADER_NOT_FOUND naming the program and the stage") {
            const core::result<shader_asset> cull = resolve_built_in_program(*written, "light_cull");
            CONJURE_REQUIRE_OK(cull);
            const core::result<shader_asset> shadow = resolve_built_in_program(
              *written,
              "shadow_depth",
              "",
              "ALPHA_MASK=0"
            );
            CONJURE_REQUIRE_OK(shadow);
            const core::result<nvrhi::ShaderHandle> noVertex = create_program_shader(
              native,
              *written,
              cull.value(),
              nvrhi::ShaderType::Vertex
            );
            CONJURE_CHECK_ERROR(noVertex, renderer_error::SHADER_NOT_FOUND);
            CHECK(noVertex.get_error().message().find("'light_cull' has no vertex stage") != std::string::npos);
            const core::result<nvrhi::ShaderHandle> noPixel = create_program_shader(
              native,
              *written,
              shadow.value(),
              nvrhi::ShaderType::Pixel
            );
            CONJURE_CHECK_ERROR(noPixel, renderer_error::SHADER_NOT_FOUND);
            CHECK(noPixel.get_error().message().find("'shadow_depth' has no pixel stage") != std::string::npos);
            const core::result<nvrhi::ShaderHandle> noCompute = create_program_shader(
              native,
              *written,
              shadow.value(),
              nvrhi::ShaderType::Compute
            );
            CONJURE_CHECK_ERROR(noCompute, renderer_error::SHADER_NOT_FOUND);
            CHECK(noCompute.get_error().message().find("'shadow_depth' has no compute stage") != std::string::npos);
            // A ShaderType the table cannot describe is refused the same way, not passed to the device.
            CONJURE_CHECK_ERROR(
              create_program_shader(native, *written, shadow.value(), nvrhi::ShaderType::Geometry),
              renderer_error::SHADER_NOT_FOUND
            );
            CHECK(device->null_stats()->shadersCreated == 0);
        }
        SUBCASE("a blob the index lists but the directory lacks is SHADER_NOT_FOUND naming the key") {
            // validate() reads the index only, so the program resolves; the missing file shows at load.
            const core::result<shader_asset> sprite = resolve_built_in_program(*written, "sprite");
            CONJURE_REQUIRE_OK(sprite);
            const core::result<nvrhi::ShaderHandle> pixel = create_program_shader(
              native,
              *written,
              sprite.value(),
              nvrhi::ShaderType::Pixel
            );
            CONJURE_CHECK_ERROR(pixel, renderer_error::SHADER_NOT_FOUND);
            const std::string message = pixel.get_error().message();
            CHECK(message.find("shader 'sprite'") != std::string::npos);
            CHECK(message.find("entry 'ps_main'") != std::string::npos);
            CHECK(device->null_stats()->shadersCreated == 0);
        }
        SUBCASE("a program that was never resolved against this library fails at the stage it lacks") {
            const core::result<shader_asset> forward = shader_asset::find_built_in("forward_pbr", "ALPHA_MASK=0");
            CONJURE_REQUIRE_OK(forward);
            const core::result<nvrhi::ShaderHandle> vertex = create_program_shader(
              native,
              *written,
              forward.value(),
              nvrhi::ShaderType::Vertex
            );
            CONJURE_CHECK_ERROR(vertex, renderer_error::SHADER_NOT_FOUND);
            CHECK(vertex.get_error().message().find("shader 'forward_pbr'") != std::string::npos);
        }
    }

    TEST_CASE(
      "binding_set_cache - equal descriptions share one set, different ones do not, and idle sets are evicted"
    ) {
        cache_fixture fixture = {};
        nvrhi::IDevice &native = *fixture.device->native_device();
        const fullscreen_resources resources(native);
        nvrhi::TextureDesc textureDesc = {};
        textureDesc.width = 4;
        textureDesc.height = 4;
        textureDesc.format = nvrhi::Format::RGBA8_UNORM;
        textureDesc.debugName = "texture";
        nvrhi::TextureHandle textureA = native.createTexture(textureDesc);
        nvrhi::TextureHandle textureB = native.createTexture(textureDesc);
        REQUIRE(textureA != nullptr);
        REQUIRE(textureB != nullptr);
        const auto describe = [&](nvrhi::ITexture *texture) {
            return resources.describe(texture);
        };
        binding_set_cache cache(native);
        nvrhi::IBindingSet *first = cache.get(fixture.layouts.fullscreen, describe(textureA));
        REQUIRE(first != nullptr);
        CHECK(cache.get(fixture.layouts.fullscreen, describe(textureA)) == first);
        CHECK(cache.size() == 1);
        CHECK(cache.hits() == 1);
        CHECK(cache.misses() == 1);
        nvrhi::IBindingSet *second = cache.get(fixture.layouts.fullscreen, describe(textureB));
        CHECK(second != first);
        CHECK(cache.size() == 2);
        CHECK(
          binding_set_cache::hash(
            fixture.layouts.fullscreen,
            describe(textureA)
          ) != binding_set_cache::hash(fixture.layouts.fullscreen, describe(textureB))
        );
        CHECK(
          binding_set_cache::hash(
            fixture.layouts.fullscreen,
            describe(textureA)
          ) == binding_set_cache::hash(fixture.layouts.fullscreen, describe(textureA))
        );
        CHECK(
          binding_set_cache::hash(
            fixture.layouts.fullscreen,
            describe(textureA)
          ) != binding_set_cache::hash(fixture.layouts.imgui, describe(textureA))
        );
        // Sets stay while used; an idle one is evicted after the window.
        cache.end_frame(1);
        CHECK(cache.get(fixture.layouts.fullscreen, describe(textureA)) == first);
        for (u64 frame = 2; frame < 60; ++frame) {
            cache.end_frame(frame);
        }
        CHECK(cache.size() == 2);
        for (u64 frame = 60; frame < 130; ++frame) {
            cache.end_frame(frame);
        }
        CHECK(cache.size() == 0);
        nvrhi::IBindingSet *recreated = cache.get(fixture.layouts.fullscreen, describe(textureA));
        CHECK(recreated != nullptr);
        CHECK(cache.misses() == 3);
        cache.clear();
        CHECK(cache.size() == 0);
    }
}
