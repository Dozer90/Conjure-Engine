#include "conjure/testing/doctest.h"

#include "conjure/testing/temp_directory.h"
#include "renderer_test_support.h"

#include "renderer/binding_layouts.h"
#include "renderer/pipeline_cache.h"
#include "renderer/shader_program_loader.h"

#include "conjure/renderer/renderer_error.h"
#include "conjure/renderer/shader_asset.h"

#include "conjure/core/error.h"
#include "conjure/core/types.h"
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
// (docs/design/02_renderer.md R2, R7, R18, 6, 10 "test_pipeline_cache"): everything is created at
// start-up from the programs of shader_asset's built-in table, blits per target format on demand
// outside frames, a missing shader is reported with its key, and binding sets are reused.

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

        cache_fixture() {
            device = renderer_support::make_device();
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
        CHECK(device->null_stats()->bindingLayoutsCreated == 11);
    }

    TEST_CASE(
      "pipeline_cache - create builds every graphics variant (twice for mesh passes) and every compute variant"
    ) {
        cache_fixture fixture = {};
        CHECK(fixture.pipelines->pipeline_count() == pipeline_cache::expected_pipeline_count());
        CHECK(pipeline_cache::expected_pipeline_count() == 14 + 7 + 7);
        for (u8 index = 0; index < static_cast<u8>(graphics_variant::COUNT); ++index) {
            const graphics_variant variant = static_cast<graphics_variant>(index);
            CAPTURE(to_string(variant));
            CHECK(fixture.pipelines->graphics(variant) != nullptr);
            if (is_mesh_variant(variant)) {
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
        CHECK(stats->graphicsPipelinesCreated == 21);
        CHECK(stats->computePipelinesCreated == 7);
        CHECK(stats->inputLayoutsCreated == 4);
        CHECK(std::string(to_string(graphics_variant::FORWARD_OPAQUE)) == "FORWARD_OPAQUE");
        CHECK(std::string(to_string(compute_variant::LIGHT_CULL)) == "LIGHT_CULL");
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
        // Code sweep F400 option B: the editor's swapchain is RGBA8_UNORM, which stores display values the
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
      "pipeline_cache - the variants, the blits, the clear and the ImGui backend use every built-in program"
    ) {
        // The table lists what the renderer loads: every entry is the program of a variant, one of the two blits,
        // the back-buffer clear, or the one program imgui_renderer.cpp resolves by name in editor builds. Interim
        // exception, removed by anti-aliasing lane L3 when it maps its variants to them: the four anti-aliasing
        // programs are listed ahead of the pipelines that will load them, so they are checked to exist and to be
        // still unused.
        // The second check fails as soon as L3 maps them, and L3 then deletes antiAliasingPrograms and its branch.
        const std::array<std::string_view, 4> antiAliasingPrograms = {{
          "light_cull_msaa", "msaa_depth_resolve", "msaa_hdr_resolve", "fxaa",
        }};
        for (const std::string_view name : antiAliasingPrograms) {
            CAPTURE(name);
            CONJURE_CHECK_OK(shader_asset::find_built_in(name));
        }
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
        const core::result<shader_asset> imgui = shader_asset::find_built_in("imgui");
        CONJURE_REQUIRE_OK(imgui);
        used.push_back(imgui.value().desc());
        for (const shader_program_desc &program : shader_asset::built_in_programs()) {
            CAPTURE(program.name);
            CAPTURE(program.pixelDefines);
            CAPTURE(program.vertexDefines);
            const bool reserved = std::find(antiAliasingPrograms.begin(), antiAliasingPrograms.end(), program.name)
              != antiAliasingPrograms.end();
            if (reserved) {
                CHECK(std::find(used.begin(), used.end(), program) == used.end());
                continue;
            }
            CHECK(std::find(used.begin(), used.end(), program) != used.end());
        }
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
        nvrhi::BufferDesc constantsDesc = {};
        constantsDesc.byteSize = 1024;
        constantsDesc.isConstantBuffer = true;
        constantsDesc.isVolatile = true;
        constantsDesc.maxVersions = 16;
        constantsDesc.debugName = "constants";
        nvrhi::BufferHandle constants = native.createBuffer(constantsDesc);
        REQUIRE(constants != nullptr);
        // A structured view needs a buffer with a stride (NVRHI's validation layer refuses a constant buffer).
        nvrhi::BufferDesc structuredDesc = {};
        structuredDesc.byteSize = 256;
        structuredDesc.structStride = 16;
        structuredDesc.debugName = "structured";
        nvrhi::BufferHandle structured = native.createBuffer(structuredDesc);
        REQUIRE(structured != nullptr);
        nvrhi::TextureDesc textureDesc = {};
        textureDesc.width = 4;
        textureDesc.height = 4;
        textureDesc.format = nvrhi::Format::RGBA8_UNORM;
        textureDesc.debugName = "texture";
        nvrhi::TextureHandle textureA = native.createTexture(textureDesc);
        nvrhi::TextureHandle textureB = native.createTexture(textureDesc);
        REQUIRE(textureA != nullptr);
        REQUIRE(textureB != nullptr);
        nvrhi::SamplerHandle sampler = native.createSampler(nvrhi::SamplerDesc());
        REQUIRE(sampler != nullptr);

        const auto describe = [&](nvrhi::ITexture *texture) {
            nvrhi::BindingSetDesc desc = {};
            desc.addItem(nvrhi::BindingSetItem::ConstantBuffer(0, constants));
            desc.addItem(nvrhi::BindingSetItem::PushConstants(1, 16));
            desc.addItem(nvrhi::BindingSetItem::Texture_SRV(0, texture));
            desc.addItem(nvrhi::BindingSetItem::Texture_SRV(1, texture));
            desc.addItem(nvrhi::BindingSetItem::StructuredBuffer_SRV(2, structured));
            desc.addItem(nvrhi::BindingSetItem::Sampler(0, sampler));
            desc.addItem(nvrhi::BindingSetItem::Sampler(1, sampler));
            return desc;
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
