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

// Every pipeline the renderer uses. Material draws have back-face culled and double-sided variants.
// Selection always sees both sides. create, called by renderer::create, builds the game's single-sample
// variants (docs/design/02_renderer.md R7, 6). The following are created later, all outside frame recording.
// - The Scene view's selection mask and outline, on the first selection request (ensure_selection).
// - Reversed one-sided winding, on the first frame with a mirrored mesh at each sample count (ensure_mirrored).
// - Blit pipelines: their colour format is the target's, so they are created per format at create
//   (swapchain) and at create_render_target. A blit into a target that stores display values
//   (shader_encodes_srgb: RGBA8_UNORM or BGRA8_UNORM, every swapchain and the headless runtime's target) uses the
//   ENCODE_SRGB=1 pixel shader.
// - Clear pipelines (clear.hlsl: the back-buffer clear when the back buffers are not transfer destinations):
//   per format too; renderer::create builds the swapchain's.
// - UI pipelines (ui.hlsl, docs/design/19_ui_system.md 13.3): per display-referred target format
//   (ui_target_is_display_referred), created beside the blit of such a format at create (swapchain) and at
//   create_render_target. Their shaders and input layout are created by create, so a missing ui program fails there.
// - Multisampled pipelines: ensure_sample_count(n) creates, for one MSAA sample count, the variants that
//   draw into the multisampled targets (is_multisampled_variant), both cull modes of the mesh ones:
//   multisampled_pipeline_count() pipelines per count. renderer::create creates its configured count (a refusal
//   fails create, R7) and step 0 of renderer::render any other count, before the frame's command list opens
//   (anti-aliasing design 2.2 decision 3); a count refused there is never asked for again.
//
// The cache names no shader blob of its own (R18, code sweep F395): every variant maps to one program
// of shader_asset's built-in table (program_of), the blits to blit_program() and encoding_blit_program(),
// the clears to clear_program() and the UI pipelines to the "ui" program. Each is resolved through
// renderer/shader_program_loader.h, which validates the whole program against the shader library before a stage of
// it is created.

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
        WORLD_PARTICLES_ADDITIVE,
        SCREEN_SPRITES,
        DEBUG_DEPTH_TESTED,
        DEBUG_OVERLAY,
        TONEMAP,
        BRDF_LUT,
        DEPTH_RESOLVE,                  // msaa_depth_resolve: multisampled depth and normals to single-sample
        FXAA,
        SELECTION_MESH,
        SELECTION_SPRITE,
        SELECTION_EDGE,
        COUNT
    };

    enum class compute_variant : u8 {
        LIGHT_CULL = 0,
        SSAO_GTAO,
        SSAO_BLUR_H,
        SSAO_BLUR_V,
        EXPOSURE_HISTOGRAM,
        EXPOSURE_ADAPT,
        BLOOM_DOWN,
        BLOOM_UP,
        LIGHT_CULL_MSAA,                // light culling over every sample of a multisampled depth buffer
        MSAA_HDR_RESOLVE,
        COUNT
    };

    /// <summary>
    /// Variants that use the mesh view and material layouts.
    /// </summary>
    [[nodiscard]] constexpr bool is_mesh_variant(graphics_variant variant) noexcept {
        return variant <= graphics_variant::FORWARD_BLEND || variant == graphics_variant::SELECTION_MESH;
    }

    /// <summary>
    /// Material culling applies to the scene and its shadows. The mask covers either side of a picked surface.
    /// </summary>
    [[nodiscard]] constexpr bool has_cull_variants(graphics_variant variant) noexcept {
        return is_mesh_variant(variant) && variant != graphics_variant::SELECTION_MESH;
    }

    /// <summary>
    /// Only a Scene view requesting a selection outline needs these pipelines.
    /// </summary>
    [[nodiscard]] constexpr bool is_selection_variant(graphics_variant variant) noexcept {
        return variant == graphics_variant::SELECTION_MESH || variant == graphics_variant::SELECTION_SPRITE ||
          variant == graphics_variant::SELECTION_EDGE;
    }

    /// <summary>
    /// The variants that draw into the multisampled HDR, depth and normal targets under MSAA, and so exist once
    /// per sample count ensure_sample_count() created: the prepass, forward, skybox, world sprite and debug
    /// draw variants. The shadow, screen-space, post and resolve variants always render single-sample.
    /// </summary>
    [[nodiscard]] constexpr bool is_multisampled_variant(graphics_variant variant) noexcept {
        switch (variant) {
            case graphics_variant::DEPTH_PREPASS:
            case graphics_variant::DEPTH_PREPASS_MASKED:
            case graphics_variant::FORWARD_OPAQUE:
            case graphics_variant::FORWARD_MASKED:
            case graphics_variant::FORWARD_BLEND:
            case graphics_variant::SKYBOX:
            case graphics_variant::WORLD_SPRITES:
            case graphics_variant::WORLD_PARTICLES_ADDITIVE:
            case graphics_variant::DEBUG_DEPTH_TESTED:
            case graphics_variant::DEBUG_OVERLAY: {
                return true;
            }
            case graphics_variant::SHADOW_DEPTH:
            case graphics_variant::SHADOW_DEPTH_MASKED:
            case graphics_variant::SCREEN_SPRITES:
            case graphics_variant::TONEMAP:
            case graphics_variant::BRDF_LUT:
            case graphics_variant::DEPTH_RESOLVE:
            case graphics_variant::FXAA:
            case graphics_variant::SELECTION_MESH:
            case graphics_variant::SELECTION_SPRITE:
            case graphics_variant::SELECTION_EDGE:
            case graphics_variant::COUNT: {
                return false;
            }
        }
        return false;
    }

    [[nodiscard]] const char *to_string(graphics_variant variant) noexcept;
    [[nodiscard]] const char *to_string(compute_variant variant) noexcept;

    class pipeline_cache {
        private:
            struct create_tag {};

            static constexpr usize GRAPHICS_COUNT = static_cast<usize>(graphics_variant::COUNT);
            static constexpr usize COMPUTE_COUNT = static_cast<usize>(compute_variant::COUNT);
            static constexpr usize SAMPLE_COUNT_SLOTS = 4;     // 1, 2, 4 and 8 samples, indexed by log2

            using graphics_set = std::array<nvrhi::GraphicsPipelineHandle, GRAPHICS_COUNT>;

            nvrhi::IDevice *mDevice = nullptr;
            rhi::shader_library *mShaders = nullptr;
            const binding_layouts *mLayouts = nullptr;
            // Slot 0 holds every variant once the Scene view requests selection. The others hold MSAA variants.
            std::array<graphics_set, SAMPLE_COUNT_SLOTS> mGraphics = {};
            std::array<graphics_set, SAMPLE_COUNT_SLOTS> mGraphicsDoubleSided = {};
            std::array<graphics_set, SAMPLE_COUNT_SLOTS> mGraphicsMirrored = {};
            u32 mMirroredCounts = 0;
            u32 mSampleCounts = 0;                          // bit value = a sample count whose set exists
            std::array<nvrhi::ComputePipelineHandle, COMPUTE_COUNT> mCompute = {};
            std::unordered_map<u8, nvrhi::GraphicsPipelineHandle> mBlit = {};
            std::unordered_map<u8, nvrhi::GraphicsPipelineHandle> mClear = {};
            std::unordered_map<u8, nvrhi::GraphicsPipelineHandle> mUi = {};
            nvrhi::InputLayoutHandle mMeshLayout = nullptr;
            nvrhi::InputLayoutHandle mPositionLayout = nullptr;
            nvrhi::InputLayoutHandle mSpriteLayout = nullptr;
            nvrhi::InputLayoutHandle mDebugLayout = nullptr;
            nvrhi::InputLayoutHandle mUiLayout = nullptr;
            nvrhi::ShaderHandle mBlitVertex = nullptr;
            nvrhi::ShaderHandle mBlitPixel = nullptr;               // ENCODE_SRGB=0
            nvrhi::ShaderHandle mBlitPixelEncode = nullptr;         // ENCODE_SRGB=1
            nvrhi::ShaderHandle mClearVertex = nullptr;
            nvrhi::ShaderHandle mClearPixel = nullptr;
            nvrhi::ShaderHandle mUiVertex = nullptr;
            nvrhi::ShaderHandle mUiPixel = nullptr;
            u32 mPipelinesCreated = 0;

        public:
            explicit pipeline_cache(create_tag);
            ~pipeline_cache();

            pipeline_cache(const pipeline_cache &) = delete;
            pipeline_cache &operator=(const pipeline_cache &) = delete;

        public:
            /// <summary>
            /// Resolves every program except the selection variants and creates the initial pipelines.
            /// Fails with renderer_error::SHADER_NOT_FOUND naming the key of the first stage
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

            /// <summary>
            /// The pipeline of a variant at a sample count. Only one-sided material draws use mirrored,
            /// and those pipelines stay null until ensure_mirrored succeeds for their sample count.
            /// nullptr for COUNT, for a count other than 1, 2, 4 or 8, for
            /// a count above 1 of a variant that is not is_multisampled_variant, and for a count
            /// ensure_sample_count() has not created. Selection variants stay null until ensure_selection succeeds.
            /// </summary>
            [[nodiscard]] nvrhi::IGraphicsPipeline *graphics(
              graphics_variant variant,
              bool doubleSided = false,
              u32 sampleCount = 1,
              bool mirrored = false
            ) const noexcept;

            /// <summary>
            /// The pipeline of a compute variant (compute pipelines do not depend on the sample count);
            /// nullptr for COUNT.
            /// </summary>
            [[nodiscard]] nvrhi::IComputePipeline *compute(compute_variant variant) const noexcept;

            /// <summary>
            /// True when graphics() has the pipelines of this sample count: always for 1, for 2, 4 and 8 once
            /// ensure_sample_count() created them, never for any other value.
            /// </summary>
            [[nodiscard]] bool has_sample_count(u32 sampleCount) const noexcept;

            /// <summary>
            /// Creates the multisampled pipelines of one sample count, multisampled_pipeline_count() of them,
            /// each with the state of its single-sample pipeline plus multisample rasterisation
            /// (rasterState.multisampleEnable). Call it outside frame recording (render thread, R5). Succeeds
            /// at once for 1 and for a count that exists. Fails with core::error_code::INVALID_ARGUMENT for a
            /// count other than 1, 2, 4 or 8, and with
            /// renderer_error::PIPELINE_CREATION_FAILED naming the variant and the count the device refused;
            /// a failure keeps no pipeline of that count, so has_sample_count() stays false and a later call
            /// tries the whole count again.
            /// </summary>
            [[nodiscard]] core::result<void> ensure_sample_count(u32 sampleCount);

            /// <summary>
            /// Before recording a frame with a reflection, reverse the single-sided mesh pipelines of
            /// its settled sample count. All counts use the same two single-sample shadow pipelines.
            /// Device refusal leaves the cache unchanged. The renderer can try a lower sample count
            /// or report the failure at one sample before it acquires the swapchain.
            /// </summary>
            [[nodiscard]] core::result<void> ensure_mirrored(u32 sampleCount);

            /// <summary>
            /// Builds the single-sample Scene selection pipelines once, on the render thread before recording.
            /// Failure leaves the whole selection set absent so a later request can retry.
            /// </summary>
            [[nodiscard]] core::result<void> ensure_selection();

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
            /// The game UI's pipeline for a target colour format, created on first request (outside frames): ui.hlsl
            /// with the premultiplied blend ONE, ONE_MINUS_SRC_ALPHA on colour and alpha, a scissor, no depth and no
            /// culling (layout 'ui', input ui_vertex). Fails with core::error_code::INVALID_ARGUMENT for a format UI
            /// does not draw into (not ui_target_is_display_referred) and with renderer_error::PIPELINE_CREATION_FAILED
            /// when the device refuses.
            /// </summary>
            [[nodiscard]] core::result<nvrhi::IGraphicsPipeline *> ui(rhi::texture_format targetFormat);

            /// <summary>
            /// Pipelines created so far (graphics, both windings and cull modes, compute, MSAA, blits, clears, UI).
            /// </summary>
            [[nodiscard]] u32 pipeline_count() const noexcept {
                return mPipelinesCreated;
            }

            /// <summary>
            /// Number of pipelines create() builds before selection, blits, clears, UI or multisampling.
            /// </summary>
            [[nodiscard]] static constexpr u32 expected_pipeline_count() noexcept {
                return graphics_pipeline_count(false) + static_cast<u32>(COMPUTE_COUNT);
            }

            /// <summary>
            /// The double-sided mesh mask, sprite mask and outline composite.
            /// </summary>
            [[nodiscard]] static constexpr u32 selection_pipeline_count() noexcept {
                return graphics_pipeline_count(true);
            }

            /// <summary>
            /// Number of pipelines ensure_sample_count() creates for one sample count: every multisampled
            /// variant, the mesh ones a second time double-sided.
            /// </summary>
            [[nodiscard]] static constexpr u32 multisampled_pipeline_count() noexcept {
                u32 count = 0;
                for (usize index = 0; index < GRAPHICS_COUNT; ++index) {
                    const graphics_variant variant = static_cast<graphics_variant>(index);
                    if (!is_multisampled_variant(variant)) {
                        continue;
                    }
                    ++count;
                    if (is_mesh_variant(variant)) {
                        ++count;
                    }
                }
                return count;
            }

            /// <summary>
            /// The framebuffer formats a graphics variant renders into, at a sample count (the one its
            /// graphics() pipeline of that count is created with). The count is copied as given: 1 is the only
            /// one a variant that is not is_multisampled_variant is created with.
            /// </summary>
            [[nodiscard]] static nvrhi::FramebufferInfo framebuffer_info(
              graphics_variant variant,
              u32 sampleCount = 1
            ) noexcept;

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
            [[nodiscard]] core::result<void> create_ui_shaders();
            [[nodiscard]] core::result<void> create_graphics_set(bool selection);
            [[nodiscard]] core::result<void> create_graphics(
              graphics_variant variant,
              graphics_set &single,
              graphics_set &singleDoubleSided
            );
            [[nodiscard]] core::result<void> create_compute(compute_variant variant);

            [[nodiscard]] static constexpr u32 graphics_pipeline_count(bool selection) noexcept {
                u32 count = 0;
                for (usize index = 0; index < GRAPHICS_COUNT; ++index) {
                    const graphics_variant variant = static_cast<graphics_variant>(index);
                    if (is_selection_variant(variant) == selection) {
                        count += has_cull_variants(variant) ? 2u : 1u;
                    }
                }
                return count;
            }

            /// <summary>
            /// The storage slot of a sample count: log2 of 1, 2, 4 or 8; SAMPLE_COUNT_SLOTS for any other value.
            /// </summary>
            [[nodiscard]] static usize sample_count_slot(u32 sampleCount) noexcept;
    };

    // Ten multisampled variants, five of them also double-sided.
    static_assert(pipeline_cache::multisampled_pipeline_count() == 15, "pipelines per MSAA sample count");
}
