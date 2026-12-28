#include "renderer/passes/passes.h"
#include "renderer/display_encoding.h"

#include "rhi/texture_format_mapping.h"
#include "conjure/core/assert.h"

#include <algorithm>
#include <cmath>

// Game UI (docs/design/19_ui_system.md 13.3): the last pass of a view that draws UI, after the blit, into the
// display-referred target. The renderer gives the view its UI lists in prepare_frame (renderer.cpp); this pass
// uploads them and draws every command under its own scissor, with no depth and the premultiplied blend of the
// pipeline_cache's ui pipeline.

using namespace conjure;
using namespace conjure::renderer;

namespace {
    // The first buffer sizes: a few hundred quads of UI fit without growing.
    constexpr u32 UI_PASS_INITIAL_VERTICES = 4096;
    constexpr u32 UI_PASS_INITIAL_INDICES = 6144;

    [[nodiscard]] u32 ui_pass_grow(u32 capacity, u32 needed) noexcept {
        u64 grown = std::max<u64>(capacity, 1);
        while (grown < needed) {
            grown *= 2;
        }
        return static_cast<u32>(std::min<u64>(grown, 0xFFFFFFFFull));
    }

    /// <summary>
    /// Whether a command can be drawn from its list: a known material (COVERAGE_TEXT the last), an index range inside
    /// the list whose every index names a vertex of the list and, for SDF_TEXT, an edge gain the coverage ramp accepts
    /// (finite, not negative, below UI_MAX_EDGE_GAIN). The CPU rasteriser of the UI goldens refuses the same commands
    /// one by one (19_ui_system.md 13.5), so a malformed list draws the same picture on both.
    /// </summary>
    [[nodiscard]] bool ui_pass_command_valid(const ui_draw_list &list, const ui_draw_command &command) noexcept {
        if (static_cast<u32>(command.material) > static_cast<u32>(ui_material::COVERAGE_TEXT)) {
            return false;
        }
        if (u64{command.firstIndex} + command.indexCount > list.indices.size()) {
            return false;
        }
        if (command.material == ui_material::SDF_TEXT
            && !(std::isfinite(command.edgeGain) && command.edgeGain >= 0.0f && command.edgeGain < UI_MAX_EDGE_GAIN)) {
            return false;
        }
        const auto first = list.indices.begin() + command.firstIndex;
        const usize vertexCount = list.vertices.size();
        return std::all_of(first, first + command.indexCount, [vertexCount](u32 index) { return index < vertexCount; });
    }
}

ui_pass::ui_pass(pass_shared &shared) :
    mShared(shared) {}

ui_pass::~ui_pass() {}

const char *ui_pass::name() const noexcept {
    return "ui_pass";
}

void ui_pass::setup(pass_builder &builder) {
    builder.colour_target(mShared.graph.target, 0);
}

bool ui_pass::reserve(u32 vertexCount, u32 indexCount) {
    if (mVertices == nullptr || vertexCount > mVertexCapacity) {
        const u32 capacity = ui_pass_grow(std::max(mVertexCapacity, UI_PASS_INITIAL_VERTICES), vertexCount);
        nvrhi::BufferDesc desc = {};
        desc.byteSize = u64{capacity} * sizeof(ui_vertex);
        desc.debugName = "ui_vertices";
        desc.isVertexBuffer = true;
        desc.initialState = nvrhi::ResourceStates::VertexBuffer;
        desc.keepInitialState = true;
        nvrhi::BufferHandle buffer = mShared.device->createBuffer(desc);
        if (buffer == nullptr) {
            return false;
        }
        mVertices = std::move(buffer);
        mVertexCapacity = capacity;
    }
    if (mIndices == nullptr || indexCount > mIndexCapacity) {
        const u32 capacity = ui_pass_grow(std::max(mIndexCapacity, UI_PASS_INITIAL_INDICES), indexCount);
        nvrhi::BufferDesc desc = {};
        desc.byteSize = u64{capacity} * sizeof(u32);
        desc.debugName = "ui_indices";
        desc.isIndexBuffer = true;
        desc.initialState = nvrhi::ResourceStates::IndexBuffer;
        desc.keepInitialState = true;
        nvrhi::BufferHandle buffer = mShared.device->createBuffer(desc);
        if (buffer == nullptr) {
            return false;
        }
        mIndices = std::move(buffer);
        mIndexCapacity = capacity;
    }
    return true;
}

void ui_pass::execute(pass_context &context) {
    const frame_view_state &view = *mShared.view;
    nvrhi::IFramebuffer *framebuffer = context.framebuffer();
    if (framebuffer == nullptr || mPipeline == nullptr || view.uiDraws.empty()) {
        return;
    }
    // The renderer reserved the buffers (reserve) before it added the pass to the view's graph.
    CONJURE_ASSERT(view.uiVertexCount <= mVertexCapacity && view.uiIndexCount <= mIndexCapacity);
    // Every upload before the first draw: on Vulkan a buffer write ends the render pass a draw began. An empty
    // array is not written (a write of no bytes is invalid on Vulkan).
    nvrhi::ICommandList &commandList = context.command_list();
    for (const ui_list_draw &draw : view.uiDraws) {
        const ui_draw_list &list = *draw.list;
        if (!list.vertices.empty()) {
            commandList.writeBuffer(
              mVertices,
              list.vertices.data(),
              list.vertices.size() * sizeof(ui_vertex),
              u64{draw.firstVertex} * sizeof(ui_vertex)
            );
        }
        if (!list.indices.empty()) {
            commandList.writeBuffer(
              mIndices,
              list.indices.data(),
              list.indices.size() * sizeof(u32),
              u64{draw.firstIndex} * sizeof(u32)
            );
        }
    }
    for (const ui_list_draw &draw : view.uiDraws) {
        draw_list(context, *framebuffer, draw);
        ++context.stats().uiListsDrawn;
    }
}

void ui_pass::draw_list(pass_context &context, nvrhi::IFramebuffer &framebuffer, const ui_list_draw &draw) {
    const frame_view_state &view = *mShared.view;
    const ui_draw_list &list = *draw.list;
    const nvrhi::Viewport viewport(static_cast<f32>(view.targetSize.x), static_cast<f32>(view.targetSize.y));
    for (const ui_draw_command &command : list.commands) {
        if (!ui_pass_command_valid(list, command)) {
            ++context.stats().uiCommandsRefused;
            continue;
        }
        // Whole triangles only; a remainder of one or two indices is not drawn.
        const u32 indexCount = command.indexCount - command.indexCount % 3;
        const math::urect scissor = ui_command_scissor(command.clip, draw.bounds);
        if (indexCount == 0 || scissor.is_empty()) {
            continue;
        }
        const gpu_texture &white = mShared.resources->fallback_texture(material_texture::BASE_COLOUR);
        const gpu_texture &texture = command.material == ui_material::SOLID
          ? white
          : mShared.resources->resolve_texture(command.texture);
        // A glyph page that is not ready (no id, upload pending or failed, released) resolves to white, which both
        // text materials read as the inside of every glyph: the text waits for its page instead of drawing boxes.
        const bool text = command.material == ui_material::SDF_TEXT || command.material == ui_material::COVERAGE_TEXT;
        if (text && &texture == &white) {
            continue;
        }
        // Glyph pages are sampled bilinearly with clamped edges whatever their entry says, so a page's value between
        // texels is the one the CPU rasteriser of the goldens computes. Each text material needs its own sampler for
        // that on lavapipe (#266): anisotropy blurs coverage drawn smaller or between pixels, and without it a sample
        // is rounded to 8 bits, which the edge gain of enlarged SDF text turns into visible steps. A pixel font drawn
        // at two or more times its baked size asks for nearest instead, which keeps its pixels square. An image keeps
        // its filter, and its edges are clamped too, also those of a texture that repeats on a mesh: the UI draws no
        // image past its edge, and a scaled one would show a line of its opposite edge.
        nvrhi::ISampler *sampler = nullptr;
        if (command.material == ui_material::COVERAGE_TEXT) {
            sampler = command.nearest ? mShared.pointClampSampler : mShared.linearClampSampler;
        } else {
            const sampler_filter filter = text ? sampler_filter::LINEAR : texture.filter;
            sampler = mShared.resources->sampler(filter, texture_wrap::CLAMP);
        }
        nvrhi::BindingSetDesc &desc = mShared.binding_desc();
        desc.addItem(nvrhi::BindingSetItem::PushConstants(1, gpu::UI_CONSTANTS_SIZE));
        desc.addItem(nvrhi::BindingSetItem::Texture_SRV(0, texture.texture));
        desc.addItem(nvrhi::BindingSetItem::Sampler(0, sampler));
        nvrhi::IBindingSet *set = mShared.bindingSets->get(mShared.layouts->ui, desc);
        if (set == nullptr) {
            continue;
        }

        nvrhi::GraphicsState state = {};
        state.pipeline = mPipeline;
        state.framebuffer = &framebuffer;
        state.viewport.addViewport(viewport);
        state.viewport.addScissorRect(nvrhi::Rect(
          static_cast<int>(scissor.x),
          static_cast<int>(scissor.right()),
          static_cast<int>(scissor.y),
          static_cast<int>(scissor.bottom())
        ));
        state.addBindingSet(set);
        state.addVertexBuffer(nvrhi::VertexBufferBinding().setBuffer(mVertices).setSlot(0).setOffset(0));
        nvrhi::IndexBufferBinding indexBinding = {};
        indexBinding.setBuffer(mIndices).setFormat(nvrhi::Format::R32_UINT).setOffset(0);
        state.setIndexBuffer(indexBinding);
        context.command_list().setGraphicsState(state);

        gpu::ui_constants constants = {};
        constants.targetWidth = static_cast<f32>(view.targetSize.x);
        constants.targetHeight = static_cast<f32>(view.targetSize.y);
        constants.material = static_cast<u32>(command.material);
        // The texel rule ImGui's draws follow: a linear sample is encoded before it meets the display-referred
        // vertex colour.
        const bool encodes = command.material == ui_material::IMAGE
          && imgui_encodes_texture(view.targetFormat, texture_samples_linear(rhi::to_nvrhi_format(texture.format)));
        constants.flags = encodes ? gpu::UI_FLAG_ENCODE_SRGB : 0u;
        constants.edgeGain = command.material == ui_material::SDF_TEXT ? command.edgeGain : 0.0f;
        context.command_list().setPushConstants(&constants, sizeof(constants));

        nvrhi::DrawArguments arguments = {};
        arguments.vertexCount = indexCount;
        arguments.instanceCount = 1;
        arguments.startIndexLocation = draw.firstIndex + command.firstIndex;
        arguments.startVertexLocation = draw.firstVertex;
        context.command_list().drawIndexed(arguments);
        ++context.stats().drawCalls;
        context.stats().trianglesDrawn += indexCount / 3;
    }
}
