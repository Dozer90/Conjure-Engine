#include "renderer/passes/passes.h"

// Skybox (docs/design/02_renderer.md 3.3): a fullscreen triangle at the far depth into the HDR
// target (the multisampled one under MSAA); added only when the view has an environment.

using namespace conjure;
using namespace conjure::renderer;

skybox_pass::skybox_pass(pass_shared &shared) :
    mShared(shared) {}

skybox_pass::~skybox_pass() {}

const char *skybox_pass::name() const noexcept {
    return "skybox";
}

void skybox_pass::setup(pass_builder &builder) {
    const graph_resource colour = mShared.scene_colour_attachment(builder);
    const graph_resource depth = mShared.scene_depth_attachment(builder);
    builder.colour_target(colour, 0);
    builder.depth_target(depth);
}

void skybox_pass::execute(pass_context &context) {
    nvrhi::IFramebuffer *framebuffer = context.framebuffer();
    if (framebuffer == nullptr || mShared.view->environment == nullptr) {
        return;
    }
    mShared.clear_targets_once(context, framebuffer, true, true);
    nvrhi::IBindingSet *set = mShared.fullscreen_set(
      mShared.view->environment->sky,
      nullptr,
      nullptr,
      mShared.linearClampSampler,
      nullptr
    );
    if (set == nullptr) {
        return;
    }
    nvrhi::IGraphicsPipeline *pipeline = mShared.graphics_pipeline(
      graphics_variant::SKYBOX,
      false,
      mShared.view->msaaSampleCount
    );
    if (pipeline == nullptr) {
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
