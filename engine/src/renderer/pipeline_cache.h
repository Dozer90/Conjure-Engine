#pragma once

#include "renderer/binding_layouts.h"

#include "conjure/renderer/shader_asset.h"

#include "conjure/core/result.h"
#include "conjure/core/types.h"
#include "conjure/rhi/shader_library.h"
#include "conjure/rhi/texture_format.h"

#include <nvrhi/nvrhi.h>

#include <array>
#include <memory>
#include <unordered_map>

// Every pipeline the renderer uses, created at renderer::create (docs/design/02_renderer.md R7,
// 6: "fail at init, never mid-frame"). Graphics variants are enumerated below; the mesh variants
// exist twice (back-face culled and double-sided). Blit pipelines are the one exception: their
// colour format is the target's, so they are created per format at create (swapchain) and at
// create_render_target, never during a frame. A blit into a target that stores display values
// (shader_encodes_srgb: RGBA8_UNORM, the editor's swapchain) uses the ENCODE_SRGB=1 pixel shader. Clear
// pipelines (clear.hlsl: the back-buffer clear when the back buffers are not transfer destinations) are per
// format too; renderer::create builds the swapchain's.
//
// The cache names no shader blob of its own (R18, code sweep F395): every variant maps to one program
// of shader_asset's built-in table (program_of), the blits to blit_program() and encoding_blit_program(),
// the clears to clear_program(), and create() resolves each through renderer/shader_program_loader.h,
// which validates the whole program against the shader library before a stage of it is created.

namespace conjure::renderer {

    enum class graphics_variant : u8 {
        SHADOW_DEPTH = 0,
        SHADOW_DEPTH_MASKED,
        DEPTH_PREPASS,
        DEPTH_PREPASS_MASKED,
        FORWARD_OPAQUE,
        FORWARD_MASKED,
        FORWARD_BLEND,
        SKYBOX,
        WORLD_SPRITES,
        SCREEN_SPRITES,
        DEBUG_DEPTH_TESTED,
        DEBUG_OVERLAY,
        TONEMAP,
        BRDF_LUT,
        COUNT
    };

    enum class compute_variant : u8 {
        LIGHT_CULL = 0,
        SSAO_GTAO,
        SSAO_BLUR,
        EXPOSURE_HISTOGRAM,
        EXPOSURE_ADAPT,
        BLOOM_DOWN,
        BLOOM_UP,
        COUNT
    };

    /// <summary>
    /// Mesh variants exist with back-face culling and without (double-sided materials).
    /// </summary>
    [[nodiscard]] constexpr bool is_mesh_variant(graphics_variant variant) noexcept {
        return variant <= graphics_variant::FORWARD_BLEND;
    }

    [[nodiscard]] const char *to_string(graphics_variant variant) noexcept;
    [[nodiscard]] const char *to_string(compute_variant variant) noexcept;

    class pipeline_cache {
        private:
            struct create_tag {};

            static constexpr usize GRAPHICS_COUNT = static_cast<usize>(graphics_variant::COUNT);
            static constexpr usize COMPUTE_COUNT = static_cast<usize>(compute_variant::COUNT);

            nvrhi::IDevice *mDevice = nullptr;
            rhi::shader_library *mShaders = nullptr;
            const binding_layouts *mLayouts = nullptr;
            std::array<nvrhi::GraphicsPipelineHandle, GRAPHICS_COUNT> mGraphics = {};
            std::array<nvrhi::GraphicsPipelineHandle, GRAPHICS_COUNT> mGraphicsDoubleSided = {};
            std::array<nvrhi::ComputePipelineHandle, COMPUTE_COUNT> mCompute = {};
            std::unordered_map<u8, nvrhi::GraphicsPipelineHandle> mBlit = {};
            std::unordered_map<u8, nvrhi::GraphicsPipelineHandle> mClear = {};
            nvrhi::InputLayoutHandle mMeshLayout = nullptr;
            nvrhi::InputLayoutHandle mPositionLayout = nullptr;
            nvrhi::InputLayoutHandle mSpriteLayout = nullptr;
            nvrhi::InputLayoutHandle mDebugLayout = nullptr;
            nvrhi::ShaderHandle mBlitVertex = nullptr;
            nvrhi::ShaderHandle mBlitPixel = nullptr;               // ENCODE_SRGB=0
            nvrhi::ShaderHandle mBlitPixelEncode = nullptr;         // ENCODE_SRGB=1
            nvrhi::ShaderHandle mClearVertex = nullptr;
            nvrhi::ShaderHandle mClearPixel = nullptr;
            u32 mPipelinesCreated = 0;

        public:
            explicit pipeline_cache(create_tag);
            ~pipeline_cache();

            pipeline_cache(const pipeline_cache &) = delete;
            pipeline_cache &operator=(const pipeline_cache &) = delete;

        public:
            /// <summary>
            /// Resolves the built-in program of every variant, of both blits and of the clear, and creates
            /// every pipeline. Fails with renderer_error::SHADER_NOT_FOUND naming the key of the first stage
            /// the library's index lacks (a program is checked whole before any of its shaders is
            /// created), the key of a listed blob that cannot be read (found when that stage is
            /// loaded) or the program the built-in table lacks, and with PIPELINE_CREATION_FAILED
            /// naming the shader, input layout or variant the device refused.
            /// </summary>
            [[nodiscard]] static core::result<std::unique_ptr<pipeline_cache>> create(
              nvrhi::IDevice &device,
              rhi::shader_library &shaders,
              const binding_layouts &layouts
            );

            [[nodiscard]] nvrhi::IGraphicsPipeline *graphics(
              graphics_variant variant,
              bool doubleSided = false
            ) const noexcept;
            [[nodiscard]] nvrhi::IComputePipeline *compute(compute_variant variant) const noexcept;

            /// <summary>
            /// The blit pipeline for a target colour format, created on first request (outside frames). Its
            /// pixel shader encodes sRGB itself when the format stores display values the hardware does not
            /// encode (shader_encodes_srgb), and copies the linear sample otherwise.
            /// </summary>
            [[nodiscard]] core::result<nvrhi::IGraphicsPipeline *> blit(rhi::texture_format targetFormat);

            [[nodiscard]] bool has_blit(rhi::texture_format targetFormat) const noexcept;

            /// <summary>
            /// The clear pipeline for a target colour format, created on first request (outside frames): a
            /// fullscreen triangle that writes the colour pushed in its 16-byte constants (layout 'clear'),
            /// with no blending and no depth. It clears a target that cannot be a transfer destination.
            /// </summary>
            [[nodiscard]] core::result<nvrhi::IGraphicsPipeline *> clear(rhi::texture_format targetFormat);

            /// <summary>
            /// Pipelines created so far (graphics, both cull modes, compute, blits, clears).
            /// </summary>
            [[nodiscard]] u32 pipeline_count() const noexcept {
                return mPipelinesCreated;
            }

            /// <summary>
            /// Number of pipelines create() builds before any blit or clear: every graphics variant, the mesh
            /// variants a second time double-sided, and every compute variant.
            /// </summary>
            [[nodiscard]] static constexpr u32 expected_pipeline_count() noexcept {
                return static_cast<u32>(GRAPHICS_COUNT) + 7 + static_cast<u32>(COMPUTE_COUNT);
            }

            /// <summary>
            /// The framebuffer formats a graphics variant renders into.
            /// </summary>
            [[nodiscard]] static nvrhi::FramebufferInfo framebuffer_info(graphics_variant variant) noexcept;

            /// <summary>
            /// The built-in program a graphics variant is created from (variants that differ only in
            /// pipeline state share one), looked up in shader_asset's table without a shader library.
            /// Fails with core::error_code::NOT_FOUND when the table has no such program, and for COUNT.
            /// </summary>
            [[nodiscard]] static core::result<shader_asset> program_of(graphics_variant variant);

            /// <summary>
            /// The built-in program a compute variant is created from, looked up in shader_asset's
            /// table without a shader library. Fails with core::error_code::NOT_FOUND when the table has
            /// no such program, and for COUNT.
            /// </summary>
            [[nodiscard]] static core::result<shader_asset> program_of(compute_variant variant);

            /// <summary>
            /// The built-in program of the blit into a target that takes the sample as it is (ENCODE_SRGB=0:
            /// an *_SRGB or float target), looked up in shader_asset's table without a shader library. Every
            /// blit pipeline takes its vertex stage from it. Fails with core::error_code::NOT_FOUND when the
            /// table has no such program.
            /// </summary>
            [[nodiscard]] static core::result<shader_asset> blit_program();

            /// <summary>
            /// The built-in program of the blit into a target that stores display values the hardware does
            /// not encode (shader_encodes_srgb: ENCODE_SRGB=1), looked up in shader_asset's table without a
            /// shader library. Only its pixel stage is created. Fails with core::error_code::NOT_FOUND when
            /// the table has no such program.
            /// </summary>
            [[nodiscard]] static core::result<shader_asset> encoding_blit_program();

            /// <summary>
            /// The built-in program every clear pipeline is created from, looked up in shader_asset's table
            /// without a shader library. Fails with core::error_code::NOT_FOUND when the table has no such
            /// program.
            /// </summary>
            [[nodiscard]] static core::result<shader_asset> clear_program();

        private:
            [[nodiscard]] core::result<nvrhi::ShaderHandle> create_vertex_shader(graphics_variant variant);
            [[nodiscard]] core::result<void> create_input_layouts();
            [[nodiscard]] core::result<void> create_graphics(graphics_variant variant);
            [[nodiscard]] core::result<void> create_compute(compute_variant variant);
    };
}
