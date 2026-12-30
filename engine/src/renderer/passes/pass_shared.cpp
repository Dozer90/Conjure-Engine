#include "renderer/passes/passes.h"
#include "renderer/skylight.h"

#include "conjure/core/assert.h"

#include <nvrhi/utils.h>

#include <algorithm>

// Helpers every pass uses: viewport state, the cached binding sets of the mesh and fullscreen
// layouts, lazy clears, the scene attachments (single-sample, or multisampled under MSAA) and the mesh
// region draw loop.

using namespace conjure;
using namespace conjure::renderer;

namespace {
    [[nodiscard]] nvrhi::ViewportState viewport_state_of(const math::urect &rect) noexcept {
        nvrhi::ViewportState state = {};
        state.addViewport(nvrhi::Viewport(
          static_cast<f32>(rect.x),
          static_cast<f32>(rect.x + rect.width),
          static_cast<f32>(rect.y),
          static_cast<f32>(rect.y + rect.height),
          0.0f,
          1.0f
        ));
        state.addScissorRect(nvrhi::Rect(
          static_cast<int>(rect.x),
          static_cast<int>(rect.x + rect.width),
          static_cast<int>(rect.y),
          static_cast<int>(rect.y + rect.height)
        ));
        return state;
    }
}

nvrhi::ViewportState pass_shared::viewport_state() const noexcept {
    const math::uvec2 size = view->size();
    return viewport_state_of(math::urect{0, 0, size.x, size.y});
}

nvrhi::ViewportState pass_shared::placed_viewport_state() const noexcept {
    return viewport_state_of(view->viewport);
}

nvrhi::ViewportState pass_shared::ldr_viewport_state() const noexcept {
    return graph.ldrIsTarget ? placed_viewport_state() : viewport_state();
}

namespace {
    /// <summary>
    /// Binding set 0 of the mesh layout for the current view with the given shadow map textures at t3 / t4.
    /// </summary>
    nvrhi::IBindingSet *build_mesh_view_set(
      const pass_shared &shared,
      nvrhi::ITexture *shadowCascades,
      nvrhi::ITexture *shadowAtlas,
      nvrhi::ITexture *ambientOcclusion,
      nvrhi::ITexture *ambientOcclusionDepth,
      const skylight_resources *lighting
    ) {
        const view_resources &resourcesOfView = shared.frame->view(shared.view->viewIndex);
        const gpu_environment &environment = shared.view->environment != nullptr ? *shared.view->environment
          : shared.resources->fallback_environment();
        nvrhi::ITexture *white = shared.resources->fallback_texture(material_texture::BASE_COLOUR).texture.Get();
        nvrhi::ITexture *ao = ambientOcclusion != nullptr ? ambientOcclusion : white;
        nvrhi::ITexture *aoDepth = ambientOcclusionDepth != nullptr ? ambientOcclusionDepth : white;
        nvrhi::BindingSetDesc &desc = shared.binding_desc();
        auto *constants = lighting ? lighting->constants() : shared.frame->view_constants();
        desc.addItem(nvrhi::BindingSetItem::ConstantBuffer(0, constants));
        desc.addItem(nvrhi::BindingSetItem::PushConstants(1, gpu::DRAW_CONSTANTS_SIZE));
        desc.addItem(nvrhi::BindingSetItem::StructuredBuffer_SRV(0, shared.frame->instances()));
        desc.addItem(nvrhi::BindingSetItem::StructuredBuffer_SRV(1, resourcesOfView.lights));
        desc.addItem(nvrhi::BindingSetItem::StructuredBuffer_SRV(2, resourcesOfView.shadowTiles));
        desc.addItem(nvrhi::BindingSetItem::Texture_SRV(3, shadowCascades));
        desc.addItem(nvrhi::BindingSetItem::Texture_SRV(4, shadowAtlas));
        desc.addItem(nvrhi::BindingSetItem::StructuredBuffer_SRV(5, resourcesOfView.tileLists));
        desc.addItem(nvrhi::BindingSetItem::Texture_SRV(6, ao));
        auto *reflections = lighting ? lighting->reflections() : environment.prefiltered.Get();
        desc.addItem(nvrhi::BindingSetItem::Texture_SRV(7, reflections));
        desc.addItem(nvrhi::BindingSetItem::Texture_SRV(8, shared.frame->brdf_lut()));
        desc.addItem(nvrhi::BindingSetItem::Texture_SRV(9, aoDepth));
        desc.addItem(nvrhi::BindingSetItem::Sampler(1, shared.shadowSampler));
        desc.addItem(nvrhi::BindingSetItem::Sampler(2, shared.linearClampSampler));
        desc.addItem(nvrhi::BindingSetItem::Sampler(3, shared.pointClampSampler));
        auto *layout = lighting ? lighting->forward_layout() : shared.layouts->meshView.Get();
        return shared.bindingSets->get(layout, desc);
    }
}

nvrhi::IBindingSet *pass_shared::mesh_view_set(
  nvrhi::ITexture *ambientOcclusion,
  nvrhi::ITexture *ambientOcclusionDepth,
  const skylight_resources *lighting
) const {
    return build_mesh_view_set(
      *this,
      frame->shadow_cascades(),
      frame->shadow_atlas(),
      ambientOcclusion,
      ambientOcclusionDepth,
      lighting
    );
}

nvrhi::IBindingSet *pass_shared::shadow_view_set() const {
    return build_mesh_view_set(
      *this,
      frame->shadow_cascades_stand_in(),
      frame->shadow_atlas_stand_in(),
      nullptr,
      nullptr,
      nullptr
    );
}

nvrhi::IBindingSet *pass_shared::fullscreen_set(
  nvrhi::ITexture *texture0,
  nvrhi::ITexture *texture1,
  nvrhi::IBuffer *buffer2,
  nvrhi::ISampler *sampler0,
  nvrhi::ISampler *sampler1,
  bool shortLived
) const {
    nvrhi::ITexture *white = resources->fallback_texture(material_texture::BASE_COLOUR).texture.Get();
    nvrhi::IBuffer *fallbackBuffer = frame->view(view->viewIndex).exposureState;
    nvrhi::BindingSetDesc &desc = binding_desc();
    desc.addItem(nvrhi::BindingSetItem::ConstantBuffer(0, frame->view_constants()));
    desc.addItem(nvrhi::BindingSetItem::PushConstants(1, gpu::DRAW_CONSTANTS_SIZE));
    desc.addItem(nvrhi::BindingSetItem::Texture_SRV(0, texture0 != nullptr ? texture0 : white));
    desc.addItem(nvrhi::BindingSetItem::Texture_SRV(1, texture1 != nullptr ? texture1 : white));
    desc.addItem(nvrhi::BindingSetItem::StructuredBuffer_SRV(2, buffer2 != nullptr ? buffer2 : fallbackBuffer));
    desc.addItem(nvrhi::BindingSetItem::Sampler(0, sampler0 != nullptr ? sampler0 : linearClampSampler));
    desc.addItem(nvrhi::BindingSetItem::Sampler(1, sampler1 != nullptr ? sampler1 : pointClampSampler));
    return bindingSets->get(layouts->fullscreen, desc, shortLived);
}

nvrhi::IBindingSet *pass_shared::compute_set(nvrhi::IBindingLayout *layout, const nvrhi::BindingSetDesc &desc) const {
    return bindingSets->get(layout, desc);
}

void pass_shared::clear_targets_once(
  pass_context &context,
  nvrhi::IFramebuffer *framebuffer,
  bool hdr,
  bool depth
) const {
    if (framebuffer == nullptr) {
        return;
    }
    const nvrhi::FramebufferDesc &desc = framebuffer->getDesc();
    if (hdr && !view->hdrCleared && !desc.colorAttachments.empty()) {
        const math::vec4 &clear = view->hdrClear;
        nvrhi::utils::ClearColorAttachment(
          &context.command_list(),
          framebuffer,
          0,
          nvrhi::Color(clear.x, clear.y, clear.z, clear.w)
        );
        view->hdrCleared = true;
    }
    if (depth && !view->depthCleared && desc.depthAttachment.valid()) {
        // Reverse-Z: the far plane is depth 0.
        nvrhi::utils::ClearDepthStencilAttachment(&context.command_list(), framebuffer, 0.0f, 0);
        view->depthCleared = true;
    }
}

graph_texture_desc pass_shared::target_desc(
  rhi::texture_format format,
  u32 sampleCount,
  const char *debugName
) const noexcept {
    graph_texture_desc desc = {};
    const math::uvec2 size = view->size();
    desc.width = size.x;
    desc.height = size.y;
    desc.sampleCount = sampleCount;
    desc.format = format;
    desc.isRenderTarget = true;
    desc.debugName = debugName;
    return desc;
}

graph_texture_desc pass_shared::hdr_desc(u32 sampleCount) const noexcept {
    const char *name = sampleCount > 1 ? "msaa_hdr" : "hdr";
    graph_texture_desc desc = target_desc(rhi::texture_format::RGBA16_FLOAT, sampleCount, name);
    const math::vec4 &clear = view->hdrClear;
    desc.clearValue = nvrhi::Color(clear.x, clear.y, clear.z, clear.w);
    return desc;
}

nvrhi::IGraphicsPipeline *pass_shared::graphics_pipeline(
  graphics_variant variant,
  bool doubleSided,
  u32 sampleCount,
  bool mirrored
) const noexcept {
    nvrhi::IGraphicsPipeline *pipeline = pipelines->graphics(variant, doubleSided, sampleCount, mirrored);
    CONJURE_ASSERT(
      pipeline != nullptr,
      "{} has no pipeline at {} samples: the frame's MSAA sample count was not settled",
      to_string(variant),
      sampleCount
    );
    return pipeline;
}

graph_resource pass_shared::scene_colour_attachment(pass_builder &builder) {
    if (multisampled()) {
        if (graph.msaaHdr == INVALID_GRAPH_RESOURCE) {
            graph.msaaHdr = builder.create_texture(hdr_desc(view->msaaSampleCount));
        }
        return graph.msaaHdr;
    }
    if (graph.hdr == INVALID_GRAPH_RESOURCE) {
        graph.hdr = builder.create_texture(hdr_desc(1));
    }
    return graph.hdr;
}

graph_resource pass_shared::scene_depth_attachment(pass_builder &builder) {
    if (multisampled()) {
        if (graph.msaaDepth == INVALID_GRAPH_RESOURCE) {
            graph.msaaDepth = builder.create_texture(
              target_desc(rhi::texture_format::D32_FLOAT, view->msaaSampleCount, "msaa_depth")
            );
        }
        return graph.msaaDepth;
    }
    if (graph.depth == INVALID_GRAPH_RESOURCE) {
        graph.depth = builder.create_texture(target_desc(rhi::texture_format::D32_FLOAT, 1, "depth"));
    }
    return graph.depth;
}

graph_resource pass_shared::normals_attachment(pass_builder &builder) {
    if (multisampled()) {
        if (graph.msaaNormals == INVALID_GRAPH_RESOURCE) {
            graph.msaaNormals = builder.create_texture(
              target_desc(rhi::texture_format::RG16_SNORM, view->msaaSampleCount, "msaa_normals")
            );
        }
        return graph.msaaNormals;
    }
    if (graph.viewNormals == INVALID_GRAPH_RESOURCE) {
        graph.viewNormals = builder.create_texture(target_desc(rhi::texture_format::RG16_SNORM, 1, "view_normals"));
    }
    return graph.viewNormals;
}

graph_resource pass_shared::ldr_output(pass_builder &builder) {
    if (graph.ldrIsTarget) {
        graph.ldr = graph.target;
        return graph.ldr;
    }
    graph.ldr = builder.create_texture(target_desc(rhi::texture_format::RGBA8_SRGB, 1, "ldr"));
    return graph.ldr;
}

void conjure::renderer::draw_mesh_region(
  pass_context &context,
  const pass_shared &shared,
  nvrhi::IFramebuffer *framebuffer,
  const nvrhi::ViewportState &viewport,
  nvrhi::IBindingSet *viewSet,
  const draw_region &region,
  mesh_pass_kind kind,
  u32 drawFlags
) {
    nvrhi::ICommandList &commandList = context.command_list();
    render_stats &stats = context.stats();
    const bool single = kind == mesh_pass_kind::SHADOW || kind == mesh_pass_kind::SELECTION;
    const u32 sampleCount = single ? 1u : shared.view->msaaSampleCount;
    const bool forward = kind == mesh_pass_kind::FORWARD_OPAQUE || kind == mesh_pass_kind::FORWARD_BLEND;
    const auto *lighting = forward ? shared.view->sky : nullptr;
    for (usize index = 0; index < region.batches.size(); ++index) {
        const draw_batch &batch = region.batches[index];
        const gpu_mesh *mesh = region.meshes[index];
        const gpu_material *material = region.materials[index];
        if (mesh == nullptr || material == nullptr || batch.submesh >= mesh->submeshes.size()) {
            continue;
        }

        graphics_variant variant = graphics_variant::COUNT;
        bool positionOnly = false;
        switch (kind) {
            case mesh_pass_kind::SHADOW: {
                if (batch.variant == draw_variant::BLENDED) {
                    continue;
                }
                variant = batch.variant == draw_variant::MASKED ? graphics_variant::SHADOW_DEPTH_MASKED
                  : graphics_variant::SHADOW_DEPTH;
                positionOnly = batch.variant != draw_variant::MASKED;
                break;
            }
            case mesh_pass_kind::PREPASS: {
                if (batch.variant == draw_variant::BLENDED) {
                    continue;
                }
                variant = batch.variant == draw_variant::MASKED ? graphics_variant::DEPTH_PREPASS_MASKED
                  : graphics_variant::DEPTH_PREPASS;
                break;
            }
            case mesh_pass_kind::SELECTION: {
                variant = graphics_variant::SELECTION_MESH;
                break;
            }
            case mesh_pass_kind::FORWARD_OPAQUE: {
                if (batch.variant == draw_variant::BLENDED) {
                    continue;
                }
                variant = batch.variant == draw_variant::MASKED ? graphics_variant::FORWARD_MASKED
                  : graphics_variant::FORWARD_OPAQUE;
                break;
            }
            case mesh_pass_kind::FORWARD_BLEND: {
                if (batch.variant != draw_variant::BLENDED) {
                    continue;
                }
                variant = graphics_variant::FORWARD_BLEND;
                break;
            }
        }

        nvrhi::GraphicsState state = {};
        state.pipeline = lighting ? lighting->forward(variant, batch.doubleSided, sampleCount, batch.mirrored)
          : shared.graphics_pipeline(variant, batch.doubleSided, sampleCount, batch.mirrored);
        if (state.pipeline == nullptr) {
            continue;
        }
        state.framebuffer = framebuffer;
        state.viewport = viewport;
        state.addBindingSet(viewSet);
        state.addBindingSet(material->bindingSet);
        state.addVertexBuffer(nvrhi::VertexBufferBinding().setBuffer(mesh->stream0).setSlot(0).setOffset(0));
        if (!positionOnly) {
            state.addVertexBuffer(nvrhi::VertexBufferBinding().setBuffer(mesh->stream1).setSlot(1).setOffset(0));
        }
        state.setIndexBuffer(
          nvrhi::IndexBufferBinding().setBuffer(mesh->indices).setFormat(nvrhi::Format::R32_UINT).setOffset(0)
        );
        commandList.setGraphicsState(state);

        gpu::draw_constants constants = {};
        constants.firstInstance = region.firstInstance + batch.firstItem;
        constants.flags = drawFlags;
        if (kind == mesh_pass_kind::SELECTION) {
            // selection_mesh.hlsl chooses the material's cutoff, a transparent texel, or no alpha test.
            constants.flags = static_cast<u32>(batch.variant);
            constants.param0 = static_cast<f32>(shared.view->selection.samplesPerAxis);
            constants.param1 = shared.view->opaqueBatchCount != 0 ? 1.0f : 0.0f;
        }
        commandList.setPushConstants(&constants, sizeof(constants));

        const submesh &part = mesh->submeshes[batch.submesh];
        nvrhi::DrawArguments arguments = {};
        arguments.vertexCount = part.indexCount;
        arguments.instanceCount = batch.instanceCount;
        arguments.startIndexLocation = part.firstIndex;
        arguments.startVertexLocation = 0;
        arguments.startInstanceLocation = 0;
        commandList.drawIndexed(arguments);

        ++stats.drawCalls;
        if (kind != mesh_pass_kind::SELECTION) {
            stats.instancesDrawn += batch.instanceCount;
        }
        stats.trianglesDrawn += (part.indexCount / 3) * batch.instanceCount;
    }
}
