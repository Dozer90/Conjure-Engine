#include "editor/kit/shaded_line.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <array>
#include <cmath>

namespace conjure::editor::kit {

    namespace {
        [[nodiscard]] ImU32 shaded_line_to_imcolour(const theme_colour &colour) noexcept {
            return IM_COL32(colour.r, colour.g, colour.b, colour.a);
        }

        [[nodiscard]] ImU32 clear_of(ImU32 colour) noexcept {
            return colour & ~IM_COL32_A_MASK;
        }

        [[nodiscard]] bool finite(const math::vec2 &value) noexcept {
            return std::isfinite(value.x) && std::isfinite(value.y);
        }

        /// <summary>
        /// The vertices across one end of the line, from one side to the other: their offsets from the end along the
        /// line's normal and whether each is the end's colour (true) or clear (false).
        /// </summary>
        struct cross_section {
            std::array<f32, 4> offsets = {};
            std::array<bool, 4> opaque = {};
            u32 count = 0;
        };

        /// <summary>
        /// ImGui's own line cross-sections (ImDrawList::AddPolyline): without anti-aliasing two vertices the width
        /// apart; anti-aliased and at most a fringe wide, the centre in colour with a clear vertex a fringe out on each
        /// side; wider, an opaque core of the width less the fringe with the clear vertices a fringe beyond it.
        /// </summary>
        [[nodiscard]] cross_section cross_section_of(f32 width, bool antiAliased, f32 fringe) noexcept {
            cross_section section = {};
            if (!antiAliased) {
                section.offsets = {width * 0.5f, -width * 0.5f, 0.0f, 0.0f};
                section.opaque = {true, true, false, false};
                section.count = 2;
                return section;
            }
            const f32 core = (width - fringe) * 0.5f;
            if (core <= 0.0f) {
                section.offsets = {fringe, 0.0f, -fringe, 0.0f};
                section.opaque = {false, true, false, false};
                section.count = 3;
                return section;
            }
            section.offsets = {core + fringe, core, -core, -core - fringe};
            section.opaque = {false, true, true, false};
            section.count = 4;
            return section;
        }
    }

    u32 paint_shaded_line(
      const painter &paint,
      const math::vec2 &from,
      const math::vec2 &to,
      const theme_colour &fromColour,
      const theme_colour &toColour,
      f32 thickness
    ) {
        ImDrawList *drawList = paint.draw_list();
        if (drawList == nullptr || !finite(from) || !finite(to) || !std::isfinite(thickness)) {
            return 0;
        }
        if (fromColour.a == 0 && toColour.a == 0) {
            return 0;
        }
        const math::vec2 along = to - from;
        const f32 length = std::sqrt(along.x * along.x + along.y * along.y);
        const f32 width = thickness > 0.0f ? thickness : paint.tokens().px(metric::LINE_WIDTH);
        if (!(length > 0.0f) || !std::isfinite(length) || !(width > 0.0f)) {
            return 0;
        }
        const math::vec2 normal(-along.y / length, along.x / length);
        const bool antiAliased = (drawList->Flags & ImDrawListFlags_AntiAliasedLines) != 0;
        const cross_section section = cross_section_of(width, antiAliased, drawList->_FringeScale);

        // Two cross-sections, one at each end, joined by a quad (two triangles) per band between their vertices.
        const u32 vertices = section.count * 2;
        const u32 bands = section.count - 1;
        const u32 indices = bands * 6;
        drawList->PrimReserve(static_cast<int>(indices), static_cast<int>(vertices));
        const ImVec2 uv = drawList->_Data->TexUvWhitePixel;
        const ImDrawIdx base = static_cast<ImDrawIdx>(drawList->_VtxCurrentIdx);
        const std::array<math::vec2, 2> ends = {from, to};
        const std::array<ImU32, 2> colours = {shaded_line_to_imcolour(fromColour), shaded_line_to_imcolour(toColour)};
        for (usize end = 0; end < ends.size(); ++end) {
            for (u32 index = 0; index < section.count; ++index) {
                const math::vec2 position = ends[end] + normal * section.offsets[index];
                const ImU32 colour = section.opaque[index] ? colours[end] : clear_of(colours[end]);
                drawList->PrimWriteVtx(ImVec2(position.x, position.y), uv, colour);
            }
        }
        for (u32 band = 0; band < bands; ++band) {
            const ImDrawIdx fromSide = static_cast<ImDrawIdx>(base + band);
            const ImDrawIdx fromNext = static_cast<ImDrawIdx>(base + band + 1);
            const ImDrawIdx toSide = static_cast<ImDrawIdx>(base + section.count + band);
            const ImDrawIdx toNext = static_cast<ImDrawIdx>(base + section.count + band + 1);
            drawList->PrimWriteIdx(fromSide);
            drawList->PrimWriteIdx(fromNext);
            drawList->PrimWriteIdx(toNext);
            drawList->PrimWriteIdx(fromSide);
            drawList->PrimWriteIdx(toNext);
            drawList->PrimWriteIdx(toSide);
        }
        return vertices;
    }
}
