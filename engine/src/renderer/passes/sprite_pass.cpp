#include "renderer/passes/passes.h"

#include <algorithm>

// Sprites (docs/design/02_renderer.md R12, 3.9): WORLD runs draw into the HDR target (the
// multisampled one under MSAA) after the blended meshes (depth-tested, premultiplied alpha), SCREEN runs
// after tonemapping (and FXAA) into the LDR target in pixel space. One drawIndexed per run, also in a
// view with world sprites beyond its far limit, which has indices of its own; the sampler follows the
// texture's filter.

using namespace conjure;
using namespace conjure::renderer;

namespace {
    [[nodiscard]] sprite_binding prepare_sprite_binding(
      const pass_shared &shared, const sprite_run &run, nvrhi::ITexture *sceneDepth
    ) {
        const gpu_texture &texture = shared.resources->resolve_texture(run.texture);
        nvrhi::IBindingSet *set = shared.fullscreen_set(
          texture.texture,
          sceneDepth,
          nullptr,
          shared.resources->sampler(sampler_filter::LINEAR, texture.wrap),
          shared.resources->sampler(sampler_filter::POINT, texture.wrap)
        );
        return {set, texture.filter == sampler_filter::POINT};
    }
}

sprite_pass::sprite_pass(pass_shared &shared, sprite_space space) :
    mShared(shared),
    mSpace(space) {}

sprite_pass::~sprite_pass() {}

const char *sprite_pass::name() const noexcept {
    return mSpace == sprite_space::WORLD ? "world_sprites" : "screen_sprites";
}

void sprite_pass::setup(pass_builder &builder) {
    builder.read(mShared.graph.spriteVertices);
    if (mSpace == sprite_space::WORLD) {
        const graph_resource colour = mShared.scene_colour_attachment(builder);
        const graph_resource depth = mShared.scene_depth_attachment(builder);
        builder.colour_target(colour, 0);
        builder.depth_target(depth);
    } else {
        builder.colour_target(mShared.graph.ldr, 0);
    }
}

void sprite_pass::execute(pass_context &context) {
    nvrhi::IFramebuffer *framebuffer = context.framebuffer();
    if (framebuffer == nullptr) {
        return;
    }
    if (mSpace == sprite_space::WORLD) {
        mShared.clear_targets_once(context, framebuffer, true, true);
    }
    const graphics_variant variant = mSpace == sprite_space::WORLD ? graphics_variant::WORLD_SPRITES
      : graphics_variant::SCREEN_SPRITES;
    // World sprites draw into the view's scene targets (multisampled under MSAA), screen sprites into ldr.
    const u32 sampleCount = mSpace == sprite_space::WORLD ? mShared.view->msaaSampleCount : 1u;
    nvrhi::IGraphicsPipeline *pipeline = mShared.graphics_pipeline(variant, false, sampleCount);
    if (pipeline == nullptr) {
        return;
    }
    const nvrhi::ViewportState viewport = mSpace == sprite_space::WORLD ? mShared.viewport_state()
      : mShared.ldr_viewport_state();
    const bool ownRuns = mSpace == sprite_space::WORLD && mShared.view->ownWorldRuns;
    const std::span<const sprite_run> runs = ownRuns ? std::span<const sprite_run>(mShared.view->worldRuns)
      : mShared.spriteRuns;
    for (const sprite_run &run : runs) {
        if (run.space != mSpace || run.indexCount == 0) {
            continue;
        }
        const auto &view = *mShared.view;
        const bool ribbonDraw = mSpace == sprite_space::WORLD && view.hasRibbons && view.ribbons.contains(run);
        draw_sprite_run(
          context, mShared, framebuffer, pipeline, viewport, run, 0, nullptr,
          ribbonDraw ? view.ribbons.first_vertex(run) : 0, nullptr, ribbonDraw
        );
    }
    if (mSpace == sprite_space::WORLD) {
        // Bindings reference this view's constants. Never reuse them after switching cameras.
        mParticleBindings.clear();
        for (const particle_draw &draw : mShared.view->particleDraws) {
            auto *effect = draw.additive
              ? mShared.graphics_pipeline(graphics_variant::WORLD_PARTICLES_ADDITIVE, false, sampleCount)
              : pipeline;
            if (effect != nullptr) {
                auto [slot, first] = mParticleBindings.try_emplace(draw.run.texture.to_u64());
                if (first) {
                    slot->second = prepare_sprite_binding(mShared, draw.run, nullptr);
                    ++context.stats().particleBindings;
                }
                draw_sprite_run(
                  context, mShared, framebuffer, effect, viewport, draw.run, 0, nullptr, draw.firstVertex,
                  &slot->second
                );
            }
        }
    }
}

bool conjure::renderer::sprite_in_range(
  const frame_view_state &view,
  sprite_space space,
  std::span<const sprite_vertex> quad
) noexcept {
    if (space != sprite_space::WORLD || !view.farLimit.has_value()) {
        return true;
    }
    // Opposite corners. A sheared sprite has one diagonal longer than the other.
    const math::vec3 centre = (quad[0].position + quad[2].position) * 0.5f;
    const f32 diagonal = std::max(
      glm::distance(quad[0].position, quad[2].position),
      glm::distance(quad[1].position, quad[3].position)
    );
    return view.farLimit->reaches(centre, diagonal * 0.5f);
}

void conjure::renderer::prepare_world_sprites(
  frame_view_state &view,
  const sprite_batcher &sprites,
  std::vector<u32> &frameIndices
) {
    if (!view.farLimit.has_value()) {
        return;
    }
    const auto inRange = [&view, &sprites](u32 firstIndex) {
        return sprite_in_range(view, sprite_space::WORLD, sprites.vertices().subspan(firstIndex / 6 * 4, 4));
    };
    // The batcher puts the world runs first, so together they start at index 0.
    u32 worldIndices = 0;
    for (const sprite_run &run : sprites.runs()) {
        worldIndices += run.space == sprite_space::WORLD ? run.indexCount : 0u;
    }
    u32 firstBeyond = 0;
    while (firstBeyond < worldIndices && inRange(firstBeyond)) {
        firstBeyond += 6;
    }
    if (firstBeyond == worldIndices) {
        return;
    }

    const std::span<const u32> shared = sprites.indices();
    if (frameIndices.empty()) {
        // The other views, the screen sprites and the selection outlines draw from the shared indices.
        frameIndices.assign(shared.begin(), shared.end());
    }
    view.ownWorldRuns = true;
    for (const sprite_run &run : sprites.runs()) {
        if (run.space != sprite_space::WORLD) {
            break;
        }
        sprite_run kept = run;
        kept.firstIndex = static_cast<u32>(frameIndices.size());
        for (u32 index = run.firstIndex; index < run.firstIndex + run.indexCount; index += 6) {
            if (index < firstBeyond || inRange(index)) {
                const std::span<const u32> quad = shared.subspan(index, 6);
                frameIndices.insert(frameIndices.end(), quad.begin(), quad.end());
            }
        }
        kept.indexCount = static_cast<u32>(frameIndices.size()) - kept.firstIndex;
        view.worldRuns.push_back(kept);
    }
}

void conjure::renderer::draw_sprite_run(
  pass_context &context,
  const pass_shared &shared,
  nvrhi::IFramebuffer *framebuffer,
  nvrhi::IGraphicsPipeline *pipeline,
  const nvrhi::ViewportState &viewport,
  const sprite_run &run,
  u32 group,
  nvrhi::ITexture *sceneDepth,
  u32 firstVertex,
  const sprite_binding *prepared,
  bool ribbonDraw
) {
    const auto binding = prepared != nullptr ? *prepared : prepare_sprite_binding(shared, run, sceneDepth);
    if (binding.set == nullptr) {
        return;
    }
    nvrhi::GraphicsState state = {};
    state.pipeline = pipeline;
    state.framebuffer = framebuffer;
    state.viewport = viewport;
    state.addBindingSet(binding.set);
    state.addVertexBuffer(
      nvrhi::VertexBufferBinding().setBuffer(shared.frame->sprite_vertices()).setSlot(0).setOffset(0)
    );
    nvrhi::IndexBufferBinding indexBinding = {};
    indexBinding.setBuffer(shared.frame->sprite_indices()).setFormat(nvrhi::Format::R32_UINT).setOffset(0);
    state.setIndexBuffer(indexBinding);
    context.command_list().setGraphicsState(state);

    gpu::draw_constants constants = {};
    constants.flags = (run.space == sprite_space::SCREEN ? gpu::DRAW_FLAG_SCREEN_SPACE : 0u) |
      (binding.point ? gpu::DRAW_FLAG_POINT_SAMPLER : 0u);
    if (group != 0) {
        constants.firstInstance = group;
        constants.param0 = static_cast<f32>(shared.view->selection.samplesPerAxis);
        constants.param1 = sceneDepth != nullptr ? 1.0f : 0.0f;
    }
    context.command_list().setPushConstants(&constants, sizeof(constants));

    nvrhi::DrawArguments arguments = {};
    arguments.vertexCount = run.indexCount;
    arguments.instanceCount = 1;
    arguments.startIndexLocation = run.firstIndex;
    arguments.startVertexLocation = firstVertex;
    context.command_list().drawIndexed(arguments);
    ++context.stats().drawCalls;
    if (group == 0 && !ribbonDraw) {
        context.stats().spritesDrawn += run.indexCount / 6;
    }
    context.stats().trianglesDrawn += run.indexCount / 3;
}
