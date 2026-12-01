#include "renderer/passes/passes.h"

#include "conjure/core/assert.h"

#include <nvrhi/utils.h>

// The two MSAA resolves (anti-aliasing design 2.2 decision 4, 2.3). Under MSAA the scene passes render into
// multisampled depth, normals and HDR; these passes produce the single-sample depth, view_normals and hdr every
// later pass already reads, so SSAO, exposure, bloom, tonemap and the render-target depth read-back do not
// change. Neither is a hardware resolve:
// - msaa_depth_resolve (msaa_depth_resolve.hlsl) takes each pixel's closest sample and that sample's normal, so
//   depth and normal describe one surface. It clears both outputs over the whole attachment before drawing the
//   viewport, as the single-sample prepass clear does, so nothing outside the viewport is left stale.
// - msaa_hdr_resolve (msaa_hdr_resolve.hlsl) weights each sample by its exposed brightness, so a bright edge does
//   not alias again after tonemap. It is dispatched over the whole target and writes 0 outside the viewport.

using namespace conjure;
using namespace conjure::renderer;

namespace {
    // The thread group edge of msaa_hdr_resolve.hlsl ([numthreads(8, 8, 1)]).
    constexpr u32 HDR_RESOLVE_GROUP_SIZE = 8;
}

/*===========================================================================*/
/*===========================================================================*/
// msaa_depth_resolve_pass

msaa_depth_resolve_pass::msaa_depth_resolve_pass(pass_shared &shared) :
    mShared(shared) {}

msaa_depth_resolve_pass::~msaa_depth_resolve_pass() {}

const char *msaa_depth_resolve_pass::name() const noexcept {
    return "msaa_depth_resolve";
}

void msaa_depth_resolve_pass::setup(pass_builder &builder) {
    builder.read(mShared.graph.msaaDepth);
    builder.read(mShared.graph.msaaNormals);
    // The single-sample outputs: the imported target depth when the view owns one, else transients created here
    // (the scene passes bind only the multisampled targets under MSAA, so nothing created them before).
    if (mShared.graph.depth == INVALID_GRAPH_RESOURCE) {
        mShared.graph.depth = builder.create_texture(mShared.target_desc(rhi::texture_format::D32_FLOAT, 1, "depth"));
    }
    if (mShared.graph.viewNormals == INVALID_GRAPH_RESOURCE) {
        mShared.graph.viewNormals = builder.create_texture(
          mShared.target_desc(rhi::texture_format::RG16_SNORM, 1, "view_normals")
        );
    }
    builder.colour_target(mShared.graph.viewNormals, 0);
    builder.depth_target(mShared.graph.depth);
}

void msaa_depth_resolve_pass::execute(pass_context &context) {
    nvrhi::IFramebuffer *framebuffer = context.framebuffer();
    if (framebuffer == nullptr) {
        return;
    }
    // Not clear_targets_once: the prepass's clear of the multisampled depth already set the view's depthCleared.
    // Both outputs are cleared whole (reverse-Z far plane 0, normals 0), then the viewport is drawn over them.
    nvrhi::utils::ClearColorAttachment(&context.command_list(), framebuffer, 0, nvrhi::Color(0.0f));
    nvrhi::utils::ClearDepthStencilAttachment(&context.command_list(), framebuffer, 0.0f, 0);
    mShared.view->resolvedDepthWritten = true;

    nvrhi::IGraphicsPipeline *pipeline = mShared.graphics_pipeline(graphics_variant::DEPTH_RESOLVE);
    nvrhi::IBindingSet *set = mShared.fullscreen_set(
      context.texture(mShared.graph.msaaDepth),
      context.texture(mShared.graph.msaaNormals),
      nullptr,
      nullptr,
      nullptr
    );
    if (pipeline == nullptr || set == nullptr) {
        return;
    }
    nvrhi::GraphicsState state = {};
    state.pipeline = pipeline;
    state.framebuffer = framebuffer;
    state.viewport = mShared.viewport_state();
    state.addBindingSet(set);
    context.command_list().setGraphicsState(state);
    gpu::draw_constants constants = {};
    context.command_list().setPushConstants(&constants, sizeof(constants));
    nvrhi::DrawArguments arguments = {};
    arguments.vertexCount = 3;
    context.command_list().draw(arguments);
    ++context.stats().drawCalls;
    ++context.stats().trianglesDrawn;
}

/*===========================================================================*/
/*===========================================================================*/
// msaa_hdr_resolve_pass

msaa_hdr_resolve_pass::msaa_hdr_resolve_pass(pass_shared &shared) :
    mShared(shared) {}

msaa_hdr_resolve_pass::~msaa_hdr_resolve_pass() {}

const char *msaa_hdr_resolve_pass::name() const noexcept {
    return "msaa_hdr_resolve";
}

void msaa_hdr_resolve_pass::setup(pass_builder &builder) {
    CONJURE_ASSERT(
      mShared.graph.hdr == INVALID_GRAPH_RESOURCE,
      "msaa_hdr_resolve: a pass created the single-sample hdr under MSAA"
    );
    builder.read(mShared.graph.msaaHdr);
    builder.read(mShared.graph.exposureState);
    // Written by compute: an unordered-access texture, read as a shader resource by exposure, bloom and tonemap.
    graph_texture_desc hdr = {};
    hdr.width = mShared.view->targetSize.x;
    hdr.height = mShared.view->targetSize.y;
    hdr.format = rhi::texture_format::RGBA16_FLOAT;
    hdr.isUnorderedAccess = true;
    hdr.debugName = "hdr";
    mShared.graph.hdr = builder.create_texture(hdr);
    builder.write(mShared.graph.hdr);
}

void msaa_hdr_resolve_pass::execute(pass_context &context) {
    nvrhi::ITexture *multisampled = context.texture(mShared.graph.msaaHdr);
    nvrhi::ITexture *resolved = context.texture(mShared.graph.hdr);
    if (multisampled == nullptr || resolved == nullptr) {
        return;
    }
    nvrhi::ICommandList &commandList = context.command_list();
    if (!mShared.view->hdrCleared) {
        // Every pass that draws into the multisampled HDR clears it first; one that skipped itself (no framebuffer,
        // no binding set) leaves it as the pool handed it out, so it is cleared here before it is read.
        const math::vec4 &clear = mShared.view->hdrClear;
        commandList.clearTextureFloat(
          multisampled,
          nvrhi::AllSubresources,
          nvrhi::Color(clear.x, clear.y, clear.z, clear.w)
        );
        mShared.view->hdrCleared = true;
    }
    nvrhi::IBuffer *exposure = mShared.frame->view(mShared.view->viewIndex).exposureState;
    nvrhi::BindingSetDesc &desc = mShared.binding_desc();
    desc.addItem(nvrhi::BindingSetItem::ConstantBuffer(0, mShared.frame->view_constants()));
    desc.addItem(nvrhi::BindingSetItem::PushConstants(1, gpu::DRAW_CONSTANTS_SIZE));
    desc.addItem(nvrhi::BindingSetItem::Texture_SRV(0, multisampled));
    desc.addItem(nvrhi::BindingSetItem::StructuredBuffer_SRV(1, exposure));
    desc.addItem(nvrhi::BindingSetItem::Texture_UAV(0, resolved));
    nvrhi::IBindingSet *set = mShared.compute_set(mShared.layouts->msaaResolve, desc);
    nvrhi::IComputePipeline *pipeline = mShared.pipelines->compute(compute_variant::MSAA_HDR_RESOLVE);
    if (set == nullptr || pipeline == nullptr) {
        return;
    }
    nvrhi::ComputeState state = {};
    state.pipeline = pipeline;
    state.addBindingSet(set);
    commandList.setComputeState(state);
    gpu::draw_constants constants = {};
    commandList.setPushConstants(&constants, sizeof(constants));
    // The whole target, not the viewport: the shader writes 0 outside it (the 1x whole-attachment clear).
    const math::uvec2 size = mShared.view->targetSize;
    const u32 groupsX = (size.x + HDR_RESOLVE_GROUP_SIZE - 1) / HDR_RESOLVE_GROUP_SIZE;
    const u32 groupsY = (size.y + HDR_RESOLVE_GROUP_SIZE - 1) / HDR_RESOLVE_GROUP_SIZE;
    commandList.dispatch(groupsX, groupsY, 1);
    ++context.stats().dispatches;
}
