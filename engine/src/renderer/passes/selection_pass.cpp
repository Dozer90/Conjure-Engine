#include "renderer/passes/passes.h"

#include <nvrhi/utils.h>

#include <algorithm>
#include <cmath>
#include <limits>

// Scene selection (#277). One independent reverse-Z buffer resolves overlaps between selected surfaces.
// The mask stores the winning group, negated when the view's opaque depth hides it. The contour sees a
// change of group even where two selected shapes touch. Children in the same group have no internal seam.

using namespace conjure;
using namespace conjure::renderer;

namespace {

    [[nodiscard]] u32 group_of(const selection_outline &outline, u32 entityId, u32 generation) noexcept {
        const auto &members = outline.members;
        const auto found = std::ranges::lower_bound(members, entityId, {}, &outline_member::entityId);
        if (found == members.end() || found->entityId != entityId || found->entityGeneration != generation) {
            return 0;
        }
        return found->group;
    }

    // Project the bounds conservatively, once on the CPU. An AABB crossing the eye can project beyond
    // all of its front corners. Use the whole view in that case and let normal clipping do the work.
    struct selection_bounds {
        math::vec2 size = math::vec2(0.0f);
        math::vec2 low = math::vec2(std::numeric_limits<f32>::max());
        math::vec2 high = math::vec2(-std::numeric_limits<f32>::max());

        void include(const math::vec2 &pixel) noexcept {
            low = glm::min(low, pixel);
            high = glm::max(high, pixel);
        }

        void project(const math::mat4 &clipFromWorld, const math::vec3 &point) noexcept {
            const math::vec4 clip = clipFromWorld * math::vec4(point, 1.0f);
            if (clip.w <= 0.0f) {
                include(math::vec2(0.0f));
                include(size);
                return;
            }
            include((math::vec2(clip.x, -clip.y) / clip.w + 1.0f) * 0.5f * size);
        }

        void project(const math::mat4 &clipFromWorld, const math::aabb &box) noexcept {
            for (u32 corner = 0; corner < 8; ++corner) {
                const math::vec3 point(
                  (corner & 1u) != 0 ? box.max.x : box.min.x,
                  (corner & 2u) != 0 ? box.max.y : box.min.y,
                  (corner & 4u) != 0 ? box.max.z : box.min.z
                );
                project(clipFromWorld, point);
            }
        }

        [[nodiscard]] math::urect scissor(f32 width) const noexcept {
            const f32 pad = std::ceil(width * 0.5f) + 2.0f;
            const math::vec2 start = glm::max(glm::floor(low - pad), math::vec2(0.0f));
            const math::vec2 end = glm::min(glm::ceil(high + pad), size);
            if (!(start.x < end.x && start.y < end.y)) {
                return {};
            }
            return math::urect{
                static_cast<u32>(start.x), static_cast<u32>(start.y),
                static_cast<u32>(end.x - start.x), static_cast<u32>(end.y - start.y)
            };
        }
    };

    void select_meshes(
      frame_view_state &view,
      const render_scene &scene,
      std::span<const draw_item> items,
      std::span<gpu::instance> instances,
      const math::mat4 &clipFromWorld,
      selection_bounds &bounds
    ) {
        const draw_region &main = view.main;
        draw_region &selected = view.selection.meshes;
        selected.firstInstance = main.firstInstance;
        for (usize index = 0; index < main.batches.size(); ++index) {
            const draw_batch &batch = main.batches[index];
            bool contiguous = false;
            for (u32 offset = 0; offset < batch.instanceCount; ++offset) {
                const u32 item = batch.firstItem + offset;
                const mesh_instance &source = scene.meshes[items[item].instanceIndex];
                const u32 group = group_of(*view.view->outline, source.entityId, source.entityGeneration);
                if (group == 0) {
                    contiguous = false;
                    continue;
                }
                instances[main.firstInstance + item].normal2.w = static_cast<f32>(group);
                bounds.project(clipFromWorld, source.worldBounds);
                if (!contiguous) {
                    selected.batches.push_back(batch);
                    selected.batches.back().firstItem = item;
                    selected.batches.back().instanceCount = 0;
                    selected.meshes.push_back(main.meshes[index]);
                    selected.materials.push_back(main.materials[index]);
                    contiguous = true;
                }
                ++selected.batches.back().instanceCount;
                ++selected.instanceCount;
            }
        }
    }

    void select_sprites(
      frame_view_state &view,
      const render_scene &scene,
      const sprite_batcher &sprites,
      const math::mat4 &clipFromWorld,
      selection_bounds &bounds
    ) {
        std::vector<selected_sprites> &selected = view.selection.sprites;
        for (const sprite_run &run : sprites.runs()) {
            u32 previousGroup = 0;
            for (u32 offset = 0; offset < run.indexCount; offset += 6) {
                const u32 first = run.firstIndex + offset;
                const u32 quad = first / 6;
                const sprite &source = scene.sprites[sprites.source_indices()[quad]];
                const u32 group = group_of(*view.view->outline, source.entityId, source.entityGeneration);
                const std::span<const sprite_vertex> corners = sprites.vertices().subspan(quad * 4, 4);
                if (group == 0 || !sprite_in_range(view, run.space, corners)) {
                    previousGroup = 0;
                    continue;
                }
                if (previousGroup != group) {
                    selected.push_back(selected_sprites{run, group});
                    selected.back().run.firstIndex = first;
                    selected.back().run.indexCount = 0;
                    previousGroup = group;
                }
                selected.back().run.indexCount += 6;
                for (const sprite_vertex &vertex : corners) {
                    if (run.space == sprite_space::WORLD) {
                        bounds.project(clipFromWorld, vertex.position);
                    } else {
                        bounds.include(math::vec2(vertex.position));
                    }
                }
            }
        }
    }

    void select_volumes(frame_view_state &view, const math::mat4 &clipFromWorld) {
        for (const auto &shape : view.view->outline->volumes) {
            const auto &outline = *view.view->outline;
            const f32 strength = outline.tintFromInside ? 0.0f : region_weight(shape, view.view->cameraPosition);
            if (strength >= 1.0f) {
                continue;
            }
            const auto basis = glm::transpose(shape.worldToBox);
            const math::vec3 extent = glm::abs(basis[0]) * shape.halfSize.x + glm::abs(basis[1]) * shape.halfSize.y +
              glm::abs(basis[2]) * shape.halfSize.z + (shape.radius + shape.fadeDistance);
            selection_bounds projection = {};
            projection.size = math::vec2(view.size());
            projection.project(clipFromWorld, math::aabb{shape.centre - extent, shape.centre + extent});
            const auto bounds = projection.scissor(0.0f);
            if (bounds.is_empty()) {
                continue;
            }
            // Five float4s per draw at t2 in selection_edge. Only selected, visible shapes need an upload.
            view.selection.volumeBounds.push_back(bounds);
            auto &data = view.selection.volumeData;
            data.emplace_back(shape.centre, shape.radius);
            data.emplace_back(shape.halfSize, shape.fadeDistance);
            data.emplace_back(basis[0], 1.0f - strength);
            data.emplace_back(basis[1], outline.tintFromInside ? 1.0f : 0.0f);
            data.emplace_back(basis[2], 0.0f);
        }
    }

    [[nodiscard]] nvrhi::ViewportState selection_viewport(
      const frame_view_state &view,
      bool placed,
      u32 scale,
      const math::urect &bounds
    ) noexcept {
        const u32 x = placed ? view.viewport.x : 0u;
        const u32 y = placed ? view.viewport.y : 0u;
        nvrhi::ViewportState viewport = {};
        viewport.addViewport(nvrhi::Viewport(
          static_cast<f32>(x), static_cast<f32>(x + view.size().x * scale),
          static_cast<f32>(y), static_cast<f32>(y + view.size().y * scale), 0.0f, 1.0f
        ));
        viewport.addScissorRect(nvrhi::Rect(
          static_cast<int>(x + bounds.x * scale),
          static_cast<int>(x + (bounds.x + bounds.width) * scale),
          static_cast<int>(y + bounds.y * scale),
          static_cast<int>(y + (bounds.y + bounds.height) * scale)
        ));
        return viewport;
    }
}

void conjure::renderer::prepare_selection(
  frame_view_state &view,
  const render_scene &scene,
  std::span<const draw_item> items,
  std::span<gpu::instance> instances,
  const sprite_batcher &sprites,
  const math::mat4 &clipFromWorld,
  u32 maxDimension
) {
    const selection_outline &outline = *view.view->outline;
    if (outline.colour.a == 0 || !std::isfinite(outline.width) || outline.width <= 0.0f) {
        return;
    }
    select_volumes(view, clipFromWorld);
    if (outline.members.empty()) {
        return;
    }
    selection_bounds bounds = {};
    bounds.size = math::vec2(view.size());
    select_meshes(view, scene, items, instances, clipFromWorld, bounds);
    // Selection stays usable when the AO visualisation omits the sprite and blended colour passes.
    select_sprites(view, scene, sprites, clipFromWorld, bounds);
    selection_draws &draws = view.selection;
    draws.width = std::min(outline.width, 16.0f);
    draws.bounds = bounds.scissor(draws.width);
    // Four coverage samples through 4K even when the camera has no AA. Keep larger targets at native resolution
    // to bound scratch memory and avoid textures larger than the view's supported dimensions.
    const math::uvec2 size = view.size();
    constexpr u32 MAX_SUPERSAMPLED_PIXELS = 3840 * 2160;
    const bool fits = size.x <= maxDimension / 2 && size.y <= maxDimension / 2
      && static_cast<u64>(size.x) * size.y <= MAX_SUPERSAMPLED_PIXELS;
    draws.samplesPerAxis = fits ? 2u : 1u;
}

selection_mask_pass::selection_mask_pass(pass_shared &shared) :
    mShared(shared) {}

const char *selection_mask_pass::name() const noexcept {
    return "selection_mask";
}

void selection_mask_pass::setup(pass_builder &builder) {
    const frame_view_state &view = *mShared.view;
    graph_texture_desc mask = mShared.target_desc(rhi::texture_format::R32_FLOAT, 1, "selection_mask");
    mask.shortLived = true;
    mask.width *= view.selection.samplesPerAxis;
    mask.height *= view.selection.samplesPerAxis;
    graph_texture_desc depth = mask;
    depth.format = rhi::texture_format::D32_FLOAT;
    depth.debugName = "selection_depth";
    mShared.graph.selectionMask = builder.create_texture(mask);
    builder.colour_target(mShared.graph.selectionMask, 0);
    builder.depth_target(builder.create_texture(depth));
    if (!view.selection.meshes.batches.empty()) {
        builder.read(mShared.graph.instances);
    }
    if (!view.selection.sprites.empty()) {
        builder.read(mShared.graph.spriteVertices);
    }
    // Only the prepass has opaque occluders. A sprite-only view may have no resolved depth at all.
    if (view.opaqueBatchCount != 0) {
        builder.read(mShared.graph.depth);
    }
}

void selection_mask_pass::execute(pass_context &context) {
    nvrhi::IFramebuffer *framebuffer = context.framebuffer();
    if (framebuffer == nullptr) {
        return;
    }
    nvrhi::utils::ClearColorAttachment(&context.command_list(), framebuffer, 0, nvrhi::Color(0.0f));
    nvrhi::utils::ClearDepthStencilAttachment(&context.command_list(), framebuffer, 0.0f, 0);
    mShared.graph.selectionCleared = true;
    const frame_view_state &view = *mShared.view;
    const selection_draws &draws = view.selection;
    const nvrhi::ViewportState viewport = selection_viewport(view, false, draws.samplesPerAxis, draws.bounds);
    nvrhi::ITexture *depth = view.opaqueBatchCount != 0 ? context.texture(mShared.graph.depth) : nullptr;
    if (!draws.meshes.batches.empty()) {
        // The mask program uses the mesh layout's t6 for the resolved depth in place of ambient occlusion.
        nvrhi::IBindingSet *set = mShared.mesh_view_set(depth);
        if (set != nullptr) {
            draw_mesh_region(context, mShared, framebuffer, viewport, set, draws.meshes, mesh_pass_kind::SELECTION, 0);
        }
    }
    if (!draws.sprites.empty()) {
        nvrhi::IGraphicsPipeline *pipeline = mShared.graphics_pipeline(graphics_variant::SELECTION_SPRITE);
        if (pipeline == nullptr) {
            return;
        }
        for (const selected_sprites &span : draws.sprites) {
            draw_sprite_run(context, mShared, framebuffer, pipeline, viewport, span.run, span.group, depth);
        }
    }
}

selection_edge_pass::selection_edge_pass(pass_shared &shared) :
    mShared(shared) {}

const char *selection_edge_pass::name() const noexcept {
    return "selection_edge";
}

void selection_edge_pass::setup(pass_builder &builder) {
    if (!mShared.view->selection.bounds.is_empty()) {
        builder.read(mShared.graph.selectionMask);
    }
    if (mShared.graph.selectionVolumes != INVALID_GRAPH_RESOURCE) {
        builder.read(mShared.graph.selectionVolumes);
        if (mShared.view->opaqueBatchCount != 0) {
            builder.read(mShared.graph.depth);
        }
    }
    builder.colour_target(mShared.graph.ldr, 0);
}

void selection_edge_pass::execute(pass_context &context) {
    nvrhi::IFramebuffer *framebuffer = context.framebuffer();
    auto *pipeline = mShared.graphics_pipeline(graphics_variant::SELECTION_EDGE);
    if (framebuffer == nullptr || pipeline == nullptr) {
        return;
    }
    const frame_view_state &view = *mShared.view;
    const core::rgba8 colour = view.view->outline->colour;
    gpu::draw_constants constants = {};
    constants.firstInstance = static_cast<u32>(colour.r) | (static_cast<u32>(colour.g) << 8)
      | (static_cast<u32>(colour.b) << 16) | (static_cast<u32>(colour.a) << 24);
    const auto draw = [&](nvrhi::IBindingSet *set, const math::urect &bounds) {
        nvrhi::GraphicsState state = {};
        state.pipeline = pipeline;
        state.framebuffer = framebuffer;
        state.viewport = selection_viewport(view, mShared.graph.ldrIsTarget, 1, bounds);
        state.addBindingSet(set);
        context.command_list().setGraphicsState(state);
        context.command_list().setPushConstants(&constants, sizeof(constants));
        nvrhi::DrawArguments arguments = {};
        arguments.vertexCount = 3;
        context.command_list().draw(arguments);
        ++context.stats().drawCalls;
        ++context.stats().trianglesDrawn;
    };

    // Composite the tint first. It can be the only overlay, with neither a mask nor an opaque prepass.
    if (mShared.graph.selectionVolumes != INVALID_GRAPH_RESOURCE) {
        auto *data = context.buffer(mShared.graph.selectionVolumes);
        auto *depth = view.opaqueBatchCount != 0 ? context.texture(mShared.graph.depth) : nullptr;
        if (data != nullptr && (view.opaqueBatchCount == 0 || depth != nullptr)) {
            if (auto *set = mShared.fullscreen_set(depth, nullptr, data, nullptr, nullptr, true)) {
                constants.param1 = depth != nullptr ? 1.0f : 0.0f;
                for (const auto &bounds : view.selection.volumeBounds) {
                    draw(set, bounds);
                    constants.flags += 5;
                }
            }
        }
    }
    if (!mShared.graph.selectionCleared) {
        return;
    }
    nvrhi::ITexture *mask = context.texture(mShared.graph.selectionMask);
    if (mask != nullptr) {
        if (auto *set = mShared.fullscreen_set(mask, nullptr, nullptr, nullptr, nullptr, true)) {
            constants.flags = 0;
            constants.param0 = static_cast<f32>(view.selection.samplesPerAxis);
            constants.param1 = view.selection.width;
            draw(set, view.selection.bounds);
        }
    }
}
