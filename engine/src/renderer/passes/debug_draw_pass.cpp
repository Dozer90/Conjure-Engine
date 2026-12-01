#include "renderer/passes/passes.h"

// Debug lines (docs/design/02_renderer.md 3.10): the depth-tested list then the overlay list, two
// draws from one vertex buffer uploaded per frame, into the view's HDR and depth (multisampled under MSAA).

using namespace conjure;
using namespace conjure::renderer;

debug_draw_pass::debug_draw_pass(pass_shared &shared) :
    mShared(shared) {}

debug_draw_pass::~debug_draw_pass() {}

const char *debug_draw_pass::name() const noexcept {
    return "debug_draw";
}

void debug_draw_pass::setup(pass_builder &builder) {
    builder.read(mShared.graph.debugVertices);
    const graph_resource colour = mShared.scene_colour_attachment(builder);
    const graph_resource depth = mShared.scene_depth_attachment(builder);
    builder.colour_target(colour, 0);
    builder.depth_target(depth);
}

void debug_draw_pass::execute(pass_context &context) {
    nvrhi::IFramebuffer *framebuffer = context.framebuffer();
    if (framebuffer == nullptr) {
        return;
    }
    mShared.clear_targets_once(context, framebuffer, true, true);
    nvrhi::IBindingSet *set = mShared.fullscreen_set(nullptr, nullptr, nullptr, nullptr, nullptr);
    if (set == nullptr) {
        return;
    }
    const u32 depthTested = mShared.view->debugDepthTestedVertices;
    const u32 overlay = mShared.view->debugOverlayVertices;
    const nvrhi::ViewportState viewport = mShared.viewport_state();
    const u32 sampleCount = mShared.view->msaaSampleCount;
    const auto drawLines = [&](graphics_variant variant, u32 first, u32 count) {
        if (count < 2) {
            return;
        }
        nvrhi::IGraphicsPipeline *pipeline = mShared.graphics_pipeline(variant, false, sampleCount);
        if (pipeline == nullptr) {
            return;
        }
        nvrhi::GraphicsState state = {};
        state.pipeline = pipeline;
        state.framebuffer = framebuffer;
        state.viewport = viewport;
        state.addBindingSet(set);
        state.addVertexBuffer(
          nvrhi::VertexBufferBinding().setBuffer(mShared.frame->debug_vertices()).setSlot(0).setOffset(0)
        );
        context.command_list().setGraphicsState(state);
        gpu::draw_constants constants = {};
        context.command_list().setPushConstants(&constants, sizeof(constants));
        nvrhi::DrawArguments arguments = {};
        arguments.vertexCount = count;
        arguments.startVertexLocation = first;
        context.command_list().draw(arguments);
        ++context.stats().drawCalls;
        context.stats().debugVerticesDrawn += count;
    };
    drawLines(graphics_variant::DEBUG_DEPTH_TESTED, 0, depthTested);
    drawLines(graphics_variant::DEBUG_OVERLAY, depthTested, overlay);
}
