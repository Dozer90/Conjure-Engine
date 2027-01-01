#pragma once

#include "conjure/core/platform_detect.h"

// The Dear ImGui render backend (docs/design/02_renderer.md 3.11, R16). Compiled only in editor
// builds (CONJURE_BUILD_EDITOR, never in Distribution); the header is empty otherwise so it still
// compiles alone. The ImGui context belongs to engine::imgui_layer (R9): this class only draws, and
// declares itself in the context (attach_to_current_context) once the layer has created it.
// Colour (code sweep F400, option B): on an RGBA8_UNORM target (every swapchain, and the headless runtime's target)
// ImGui's display-referred vertex colours are written as authored and blend in sRGB space; a draw that samples a
// texture holding linear values, an *_SRGB one (a render target, a thumbnail) or a float one (an HDR render target or
// texture), encodes the texel to sRGB in the shader. On an *_SRGB target nothing is converted.
// Filtering: a registered texture is sampled with its own filter, so pixel art (sampler_filter::POINT) shows sharp, as
// in the game; the font atlas and the render targets are linear. Clamped either way.
// With ImGui >= 1.92 it implements the texture protocol (ImGuiBackendFlags_RendererHasTextures);
// with the pinned 1.91 it uploads the font atlas once and again when the atlas changed: a new pixel
// pointer, a new size, a TexID that is not the backend's (io.Fonts->SetTexID(0) after a rebuild), or
// an explicit invalidate_font_atlas(). The owner of the context must do one of the last two after
// io.Fonts->Build(): a rebuilt atlas of the same size can land at the same address.

#if defined(CONJURE_BUILD_EDITOR) && CONJURE_BUILD_EDITOR

#include "conjure/renderer/gpu_ids.h"
#include "conjure/renderer/texture_asset.h"

#include "conjure/core/api.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"
#include "conjure/rhi/device.h"
#include "conjure/rhi/shader_library.h"
#include "conjure/rhi/texture_format.h"

#include <functional>
#include <memory>

struct ImDrawData;

namespace nvrhi {
    class ICommandList;
    class IFramebuffer;
    class ITexture;
}

namespace conjure::renderer {

    /// <summary>
    /// A texture a registered id resolves to (nullptr when it is stale) and the filter it is sampled with. Made from
    /// the texture alone it is sampled linearly.
    /// </summary>
    struct imgui_sampled_texture {
        nvrhi::ITexture *texture = nullptr;
        sampler_filter filter = sampler_filter::LINEAR;

        imgui_sampled_texture() = default;
        imgui_sampled_texture(nvrhi::ITexture *source, sampler_filter sourceFilter = sampler_filter::LINEAR) noexcept :
            texture(source),
            filter(sourceFilter) {}
    };

    /// <summary>
    /// Resolves a renderer texture id to its NVRHI texture and its filter; supplied by the renderer.
    /// </summary>
    using imgui_texture_resolver = std::function<imgui_sampled_texture(gpu_texture_id)>;

    /// <summary>
    /// Statistics of the last render().
    /// </summary>
    struct imgui_render_stats {
        u32 drawCalls = 0;
        u32 vertices = 0;
        u32 indices = 0;
        u32 texturesCreated = 0;
        u32 texturesUpdated = 0;
        u32 texturesDestroyed = 0;
        u32 commandsClipped = 0;        // draw commands whose scissor was empty after clamping
        // draws whose texel the shader encoded to sRGB: an *_SRGB or float texture on a UNORM target
        u32 srgbEncodedDraws = 0;
        u32 pointSampledDraws = 0;      // draws of a texture sampled with sampler_filter::POINT
    };

    class CONJURE_API imgui_renderer {
        private:
            struct impl;
            struct create_tag {};

            std::unique_ptr<impl> mImpl{};

        public:
            explicit imgui_renderer(create_tag);
            ~imgui_renderer();

            imgui_renderer(const imgui_renderer &) = delete;
            imgui_renderer &operator=(const imgui_renderer &) = delete;

        public:
            /// <summary>
            /// Builds the pipeline (imgui.hlsl: premultiplied alpha, scissor, no depth) for the given
            /// framebuffer colour format from the "imgui" program of shader_asset's built-in table, and
            /// declares the backend in the current ImGui context, if there is one (attach_to_current_context).
            /// Fails with renderer_error::SHADER_NOT_FOUND naming the shader key when the library's
            /// index lacks a stage of that program (both stages are checked before any device object
            /// is created) or a listed blob file cannot be read (found when that stage is loaded), with
            /// PIPELINE_CREATION_FAILED when the device refuses a shader, the layouts or the pipeline,
            /// and with RESOURCE_CREATION_FAILED when it refuses a sampler or the buffers. With a null
            /// resolver no registered texture ever resolves, so each draws with the font atlas texture.
            /// </summary>
            [[nodiscard]] static core::result<std::unique_ptr<imgui_renderer>> create(
              rhi::device &device,
              rhi::shader_library &shaders,
              rhi::texture_format targetFormat,
              imgui_texture_resolver resolver
            );

            /// <summary>
            /// Draws one frame of ImGui output into 'target' (whose colour format matches the one given at
            /// creation). Handles the texture requests carried by the draw data first (ImGui >= 1.92) or
            /// the font atlas (1.91). Declares the backend in the current context first when that context
            /// has no renderer backend yet. A null drawData or an empty frame draws nothing.
            /// </summary>
            void render(ImDrawData *drawData, nvrhi::IFramebuffer *target, nvrhi::ICommandList &commandList);

            /// <summary>
            /// Declares this backend in the current ImGui context: io.BackendRendererName and the capability
            /// flags (ImGuiBackendFlags_RendererHasVtxOffset, and RendererHasTextures under ImGui >= 1.92),
            /// which ImGui reads at NewFrame. create() does it for a context that is current then; the owner
            /// of a context created later (engine::imgui_layer::on_attach) calls it right after creating the
            /// context, and render() does it for a context that has no renderer backend yet. Without a
            /// current context it does nothing; calling it again is harmless.
            /// </summary>
            void attach_to_current_context() noexcept;

            /// <summary>
            /// Makes a renderer texture usable as an ImTextureID (returned packed as a u64). The id stays
            /// valid until unregister_texture or destruction; a stale texture draws with the font atlas
            /// texture instead. Use premultiplied for a view with KEEP_COVERAGE_ALPHA, whose colour
            /// already includes the contribution of its translucent surfaces. Set point to magnify pixel
            /// art without changing how the game samples the texture.
            /// </summary>
            [[nodiscard]] u64 register_texture(gpu_texture_id texture, bool premultiplied = false, bool point = false);

            /// <summary>
            /// Forgets a registered texture; unknown handles are ignored.
            /// </summary>
            void unregister_texture(u64 textureId);

            /// <summary>
            /// Marks the font atlas as changed so the next render() re-uploads it (ImGui 1.91: call it
            /// after io.Fonts->Build(), or reset io.Fonts->TexID to 0, which has the same effect). A
            /// no-op under the 1.92 texture protocol, where ImGui reports the change itself.
            /// </summary>
            void invalidate_font_atlas() noexcept;

            /// <summary>
            /// How many times invalidate_font_atlas() was called on this backend: what an owner that rebuilds the
            /// atlas (the editor's theme applier) is checked against.
            /// </summary>
            [[nodiscard]] u64 font_atlas_invalidations() const noexcept;

            /// <summary>
            /// Number of textures the backend currently knows (font atlas and registered ones).
            /// </summary>
            [[nodiscard]] u32 texture_count() const noexcept;

            [[nodiscard]] const imgui_render_stats &stats() const noexcept;

            /// <summary>
            /// The framebuffer colour format the pipeline was built for (the swapchain's).
            /// </summary>
            [[nodiscard]] rhi::texture_format target_format() const noexcept;

            /// <summary>
            /// True when the running ImGui implements the 1.92 texture protocol.
            /// </summary>
            [[nodiscard]] static bool uses_texture_protocol() noexcept;
    };
}

#endif
