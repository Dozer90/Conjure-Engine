#include "renderer/passes/passes.h"

// FXAA (anti-aliasing design 2.2 decision 6, 2.3): a fullscreen triangle over the view that filters the
// tonemapped ldr_scene into the LDR image (the target itself when that is RGBA8_SRGB and the view fills it),
// after tonemap and before the screen sprites, so the HUD is never blurred. fxaa.hlsl clamps every tap to the
// view, returns flat regions and the alpha unchanged and blends in linear space through the linear clamp sampler.

using namespace conjure;
using namespace conjure::renderer;

fxaa_pass::fxaa_pass(pass_shared &shared) :
    mShared(shared) {}

fxaa_pass::~fxaa_pass() {}

const char *fxaa_pass::name() const noexcept {
    return "fxaa";
}

void fxaa_pass::setup(pass_builder &builder) {
    builder.read(mShared.graph.ldrScene);
    builder.colour_target(mShared.ldr_output(builder), 0);
}

void fxaa_pass::execute(pass_context &context) {
    nvrhi::IFramebuffer *framebuffer = context.framebuffer();
    if (framebuffer == nullptr) {
        return;
    }
    nvrhi::IGraphicsPipeline *pipeline = mShared.graphics_pipeline(graphics_variant::FXAA);
    nvrhi::IBindingSet *set = mShared.fullscreen_set(
      context.texture(mShared.graph.ldrScene),
      nullptr,
      nullptr,
      mShared.linearClampSampler,
      nullptr
    );
    if (pipeline == nullptr || set == nullptr) {
        return;
    }
    nvrhi::GraphicsState state = {};
    state.pipeline = pipeline;
    state.framebuffer = framebuffer;
    state.viewport = mShared.ldr_viewport_state();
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
