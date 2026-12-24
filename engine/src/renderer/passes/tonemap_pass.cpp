#include "renderer/passes/passes.h"

// Tonemap (docs/design/02_renderer.md R11, 3.8): HDR (plus bloom and the exposure state) into the
// LDR target, which is the view's target itself when that is RGBA8_SRGB and a transient otherwise. With
// FXAA it writes the transient ldr_scene (RGBA8_SRGB) instead, which the fxaa pass filters into the LDR
// target. The HDR it reads is always single-sample: under MSAA, msaa_hdr_resolve wrote it, and with no
// scene pass at all this pass creates and clears it as without MSAA.

using namespace conjure;
using namespace conjure::renderer;

tonemap_pass::tonemap_pass(pass_shared &shared) :
    mShared(shared) {}

tonemap_pass::~tonemap_pass() {}

const char *tonemap_pass::name() const noexcept {
    return "tonemap";
}

void tonemap_pass::setup(pass_builder &builder) {
    if (mShared.graph.hdr == INVALID_GRAPH_RESOURCE) {
        // Nothing rendered into HDR: a cleared target still needs tonemapping to a defined colour.
        mShared.graph.hdr = builder.create_texture(mShared.target_desc(rhi::texture_format::RGBA16_FLOAT, 1, "hdr"));
        builder.write(mShared.graph.hdr);
    }
    builder.read(mShared.graph.hdr);
    if (mShared.view->bloom && mShared.graph.bloomMips[0] != INVALID_GRAPH_RESOURCE) {
        builder.read(mShared.graph.bloomMips[0]);
    }
    if (mShared.view->autoExposure) {
        builder.read(mShared.graph.exposureState);
    }
    if (mShared.view->fxaa) {
        mShared.graph.ldrScene = builder.create_texture(
          mShared.target_desc(rhi::texture_format::RGBA8_SRGB, 1, "ldr_scene")
        );
        builder.colour_target(mShared.graph.ldrScene, 0);
        return;
    }
    builder.colour_target(mShared.ldr_output(builder), 0);
}

void tonemap_pass::execute(pass_context &context) {
    nvrhi::IFramebuffer *framebuffer = context.framebuffer();
    if (framebuffer == nullptr) {
        return;
    }
    nvrhi::ITexture *hdr = context.texture(mShared.graph.hdr);
    if (!mShared.view->hdrCleared && hdr != nullptr) {
        // No pass wrote the HDR target this frame: clear it so the tonemap reads the view's clear colour
        // (black, or white in the ambient-occlusion debug view).
        const math::vec4 &clear = mShared.view->hdrClear;
        context.command_list().clearTextureFloat(
          hdr,
          nvrhi::AllSubresources,
          nvrhi::Color(clear.x, clear.y, clear.z, clear.w)
        );
        mShared.view->hdrCleared = true;
    }
    nvrhi::ITexture *bloom = mShared.view->bloom ? context.texture(mShared.graph.bloomMips[0]) : nullptr;
    nvrhi::IBuffer *exposure = mShared.frame->view(mShared.view->viewIndex).exposureState;
    nvrhi::IBindingSet *set = mShared.fullscreen_set(
      hdr,
      bloom,
      exposure,
      mShared.linearClampSampler,
      mShared.pointClampSampler
    );
    if (set == nullptr) {
        return;
    }
    nvrhi::GraphicsState state = {};
    state.pipeline = mShared.pipelines->graphics(graphics_variant::TONEMAP);
    state.framebuffer = framebuffer;
    // With FXAA it draws into ldr_scene, which has the view's size, else into the LDR image.
    state.viewport = mShared.view->fxaa ? mShared.viewport_state() : mShared.ldr_viewport_state();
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
