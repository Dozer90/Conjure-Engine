#include "renderer/passes/passes.h"

#include <nvrhi/utils.h>

// Depth + normal prepass (docs/design/02_renderer.md R1, 3.3): creates the view's depth buffer unless
// the view imported its render target's depth (render_target.h) or an earlier pass (the skybox of a
// blended-only view) already created one, and the octahedral view-space normals, both at the target size.
// Under MSAA both are the multisampled msaa_depth and msaa_normals (pass_shared::scene_depth_attachment,
// normals_attachment), which msaa_depth_resolve turns into the single-sample depth and view_normals.

using namespace conjure;
using namespace conjure::renderer;

depth_prepass::depth_prepass(pass_shared &shared) :
    mShared(shared) {}

depth_prepass::~depth_prepass() {}

const char *depth_prepass::name() const noexcept {
    return "depth_prepass";
}

void depth_prepass::setup(pass_builder &builder) {
    // A blended-only view with an environment runs the skybox first, which created and cleared the
    // depth buffer; a second one would never be cleared and the blended passes would test against it.
    // An imported target depth is cleared by whichever pass binds it first, through clear_targets_once;
    // under MSAA only msaa_depth_resolve binds it, and clears it itself.
    const graph_resource depth = mShared.scene_depth_attachment(builder);
    const graph_resource normals = mShared.normals_attachment(builder);
    builder.read(mShared.graph.instances);
    builder.colour_target(normals, 0);
    builder.depth_target(depth);
}

void depth_prepass::execute(pass_context &context) {
    nvrhi::IFramebuffer *framebuffer = context.framebuffer();
    if (framebuffer == nullptr) {
        return;
    }
    nvrhi::utils::ClearColorAttachment(&context.command_list(), framebuffer, 0, nvrhi::Color(0.0f));
    mShared.clear_targets_once(context, framebuffer, false, true);
    nvrhi::IBindingSet *viewSet = mShared.mesh_view_set(nullptr);
    draw_mesh_region(
      context,
      mShared,
      framebuffer,
      mShared.viewport_state(),
      viewSet,
      mShared.view->main,
      mesh_pass_kind::PREPASS,
      0
    );
}
