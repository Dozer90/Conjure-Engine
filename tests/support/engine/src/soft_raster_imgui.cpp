#include "conjure/testing/soft_raster.h"

#include "conjure/testing/raster_draw_list.h"

#include <imgui.h>

// The ImGui entry of soft_raster (docs/design/19_ui_system.md 13.5): ImGui's draw data converted to the core's draw
// list, built where ImGui is. Every vertex position and clip edge is mapped into target pixels with the f32 arithmetic
// the rasteriser used before the core was split from it, (value - DisplayPos) * FramebufferScale, and texture
// coordinates pass through untouched, so the core sees the same values and the kit's goldens keep their bytes.

namespace conjure::testing {

    namespace {
        /// <summary>
        /// An ImGui colour (IM_COL32's packing, whatever the build's channel order) as raster_vertex::colour holds it.
        /// </summary>
        [[nodiscard]] u32 raster_colour(ImU32 colour) noexcept {
            return pack_raster_colour(
              static_cast<u8>((colour >> IM_COL32_R_SHIFT) & 0xFFu),
              static_cast<u8>((colour >> IM_COL32_G_SHIFT) & 0xFFu),
              static_cast<u8>((colour >> IM_COL32_B_SHIFT) & 0xFFu),
              static_cast<u8>((colour >> IM_COL32_A_SHIFT) & 0xFFu)
            );
        }
    }

    raster_stats soft_raster::draw(const ImDrawData &drawData) {
        const ImVec2 offset = drawData.DisplayPos;
        const ImVec2 scale = drawData.FramebufferScale;
        raster_draw_list list = {};
        u64 callbacks = 0;

        for (i32 listIndex = 0; listIndex < drawData.CmdListsCount; ++listIndex) {
            const ImDrawList &source = *drawData.CmdLists[listIndex];
            const u32 vertexBase = static_cast<u32>(list.vertices.size());
            const u32 indexBase = static_cast<u32>(list.indices.size());
            for (const ImDrawVert &vertex : source.VtxBuffer) {
                list.vertices.push_back(raster_vertex{
                  (vertex.pos.x - offset.x) * scale.x,
                  (vertex.pos.y - offset.y) * scale.y,
                  vertex.uv.x,
                  vertex.uv.y,
                  raster_colour(vertex.col)
                });
            }
            for (const ImDrawIdx index : source.IdxBuffer) {
                list.indices.push_back(static_cast<u32>(index));
            }
            for (const ImDrawCmd &command : source.CmdBuffer) {
                if (command.UserCallback != nullptr) {
                    ++callbacks;
                    continue;
                }
                list.commands.push_back(raster_command{
                  .clip = raster_clip{
                    (command.ClipRect.x - offset.x) * scale.x,
                    (command.ClipRect.y - offset.y) * scale.y,
                    (command.ClipRect.z - offset.x) * scale.x,
                    (command.ClipRect.w - offset.y) * scale.y
                  },
                  .texture = static_cast<u64>(command.GetTexID()),
                  .vertexOffset = vertexBase + command.VtxOffset,
                  .firstIndex = indexBase + command.IdxOffset,
                  .indexCount = command.ElemCount,
                  .edgeGain = 0.0f,
                  .material = raster_material::TEXTURE
                });
            }
        }

        raster_stats stats = draw(list);
        stats.commands += callbacks;
        stats.callbacksSkipped = callbacks;
        return stats;
    }
}
