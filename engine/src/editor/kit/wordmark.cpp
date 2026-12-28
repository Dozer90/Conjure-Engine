#include "editor/kit/wordmark.h"

#include "conjure/editor/kit/icons.h"
#include "conjure/editor/kit/kit_context.h"
#include "conjure/editor/kit/widget.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <optional>
#include <string_view>
#include <utility>

namespace conjure::editor::kit {

    namespace {
        constexpr std::string_view LETTERS_ICON = "brand.wordmark";
        constexpr std::string_view FLAME_ICON = "brand.flame";

        // The gradient of docs/assets/brand/conjure-wordmark-on-dark.svg: its centre and the two columns of its
        // gradientTransform, which map the unit circle to the ellipse where the outer colour is reached.
        constexpr math::vec2 GRADIENT_CENTRE = math::vec2(553.433f, 170.051f);
        constexpr math::vec2 GRADIENT_FIRST_AXIS = math::vec2(2.084f, -126.889f);
        constexpr math::vec2 GRADIENT_SECOND_AXIS = math::vec2(98.362f, 1.615f);

        // Its two stops: the inner colour holds up to the first, the outer one from the unit circle on.
        constexpr f32 GRADIENT_START = 0.219f;
        constexpr theme_colour FLAME_INNER = {0x1a, 0x4e, 0x8e, 0xff};
        constexpr theme_colour FLAME_OUTER = {0x57, 0x9d, 0xba, 0xff};

        constexpr theme_colour WORDMARK_WHITE = {0xff, 0xff, 0xff, 0xff};

        // The steps the width moves in below its full size (wordmark_size).
        constexpr f32 WIDTH_STEP = 16.0f;

        // A mesh is cut no further once it has this many points: far above the flame's, and well within 16-bit indices.
        constexpr usize MAX_SPLIT_POINTS = 16384;

        [[nodiscard]] u8 mixed(u8 from, u8 to, f32 share) noexcept {
            const f32 start = static_cast<f32>(from);
            const f32 value = start + (static_cast<f32>(to) - start) * share;
            return static_cast<u8>(std::clamp(std::round(value), 0.0f, 255.0f));
        }

        [[nodiscard]] f32 distance_between(const math::vec2 &from, const math::vec2 &to) noexcept {
            return std::hypot(to.x - from.x, to.y - from.y);
        }

        /// <summary>
        /// One pass of split_long_edges: every edge longer than 'longest' halved once. False when no edge was.
        /// </summary>
        bool halve_long_edges(covered_mesh &mesh, f32 longest) {
            // The middles made so far, by the edge's two points, the lower index first: the triangle on the other side
            // of an edge finds the same point.
            std::map<std::pair<u32, u32>, u32> middles = {};
            const auto middle_of = [&](u32 from, u32 to) -> std::optional<u32> {
                if (distance_between(mesh.points[from], mesh.points[to]) <= longest) {
                    return std::nullopt;
                }
                const std::pair<u32, u32> edge = std::minmax(from, to);
                const auto found = middles.find(edge);
                if (found != middles.end()) {
                    return found->second;
                }
                const u32 made = static_cast<u32>(mesh.points.size());
                const math::vec2 point = (mesh.points[from] + mesh.points[to]) * 0.5f;
                const u32 covered = (static_cast<u32>(mesh.coverage[from]) + mesh.coverage[to] + 1u) / 2u;
                mesh.points.push_back(point);
                mesh.coverage.push_back(static_cast<u8>(covered));
                middles.emplace(edge, made);
                return made;
            };
            std::vector<u32> triangles = {};
            triangles.reserve(mesh.triangles.size() * 2);
            const auto add = [&triangles](u32 first, u32 second, u32 third) {
                triangles.insert(triangles.end(), {first, second, third});
            };
            for (usize start = 0; start + 2 < mesh.triangles.size(); start += 3) {
                const std::array<u32, 3> corners = {
                  mesh.triangles[start],
                  mesh.triangles[start + 1],
                  mesh.triangles[start + 2],
                };
                // The middle of the edge from each corner to the next.
                std::array<std::optional<u32>, 3> cuts = {};
                usize count = 0;
                for (usize corner = 0; corner < 3; ++corner) {
                    cuts[corner] = middle_of(corners[corner], corners[(corner + 1) % 3]);
                    count += cuts[corner].has_value() ? 1u : 0u;
                }
                if (count == 0) {
                    add(corners[0], corners[1], corners[2]);
                    continue;
                }
                if (count == 3) {
                    add(corners[0], *cuts[0], *cuts[2]);
                    add(*cuts[0], corners[1], *cuts[1]);
                    add(*cuts[2], *cuts[1], corners[2]);
                    add(*cuts[0], *cuts[1], *cuts[2]);
                    continue;
                }
                // Turned so that the first edge is cut and, with two cuts, the second one too.
                usize turn = 0;
                while (!cuts[turn].has_value() || (count == 2 && !cuts[(turn + 1) % 3].has_value())) {
                    ++turn;
                }
                const u32 from = corners[turn];
                const u32 to = corners[(turn + 1) % 3];
                const u32 opposite = corners[(turn + 2) % 3];
                const u32 middle = *cuts[turn];
                if (count == 1) {
                    add(from, middle, opposite);
                    add(middle, to, opposite);
                    continue;
                }
                const u32 second = *cuts[(turn + 1) % 3];
                add(middle, to, second);
                add(from, middle, second);
                add(from, second, opposite);
            }
            mesh.triangles = std::move(triangles);
            return !middles.empty();
        }

        /// <summary>
        /// The flame's mesh at 'pixelSize', its points relative to the corner of the icon's square; empty when the
        /// registry has no such icon. The registry draws it in white, so a vertex's alpha is its coverage.
        /// </summary>
        [[nodiscard]] covered_mesh flame_mesh(ImDrawList &target, const token_set &tokens, f32 pixelSize) {
            covered_mesh mesh = {};
            icon_registry &icons = require_kit().icons();
            if (!icons.contains(FLAME_ICON)) {
                return mesh;
            }
            ImDrawList scratch(target._Data);
            scratch._ResetForNewFrame();
            scratch.PushClipRect(ImVec2(0.0f, 0.0f), ImVec2(pixelSize, pixelSize));
            scratch.PushTextureID(target._CmdHeader.TextureId);
            (void) icons.draw(scratch, FLAME_ICON, math::vec2(0.0f, 0.0f), pixelSize, WORDMARK_WHITE, tokens);
            mesh.points.reserve(static_cast<usize>(scratch.VtxBuffer.Size));
            mesh.coverage.reserve(static_cast<usize>(scratch.VtxBuffer.Size));
            for (const ImDrawVert &vertex : scratch.VtxBuffer) {
                mesh.points.push_back(math::vec2(vertex.pos.x, vertex.pos.y));
                mesh.coverage.push_back(static_cast<u8>((vertex.col >> IM_COL32_A_SHIFT) & 0xFFu));
            }
            mesh.triangles.reserve(static_cast<usize>(scratch.IdxBuffer.Size));
            for (const ImDrawIdx index : scratch.IdxBuffer) {
                mesh.triangles.push_back(static_cast<u32>(index));
            }
            return mesh;
        }
    }

    theme_colour flame_colour(const math::vec2 &point) noexcept {
        // The point in the gradient's own circle: the inverse of its two axes.
        const f32 x = point.x - GRADIENT_CENTRE.x;
        const f32 y = point.y - GRADIENT_CENTRE.y;
        const math::vec2 &first = GRADIENT_FIRST_AXIS;
        const math::vec2 &second = GRADIENT_SECOND_AXIS;
        const f32 area = first.x * second.y - second.x * first.y;
        const f32 along = (second.y * x - second.x * y) / area;
        const f32 across = (first.x * y - first.y * x) / area;
        const f32 radius = std::hypot(along, across);
        const f32 share = std::clamp((radius - GRADIENT_START) / (1.0f - GRADIENT_START), 0.0f, 1.0f);
        return theme_colour{
          mixed(FLAME_INNER.r, FLAME_OUTER.r, share),
          mixed(FLAME_INNER.g, FLAME_OUTER.g, share),
          mixed(FLAME_INNER.b, FLAME_OUTER.b, share),
          0xff,
        };
    }

    theme_colour wordmark_ink(const token_set &tokens) noexcept {
        const theme_colour panel = tokens.colour(colour_token::PANEL);
        const theme_colour strong = tokens.colour(colour_token::STRONG);
        const bool whiteShows = theme_contrast_ratio(WORDMARK_WHITE, panel) >= theme_contrast_ratio(strong, panel);
        return whiteShows ? WORDMARK_WHITE : strong;
    }

    void split_long_edges(covered_mesh &mesh, f32 longest) {
        if (!(longest > 0.0f)) {
            return;
        }
        bool cut = true;
        while (cut && mesh.points.size() < MAX_SPLIT_POINTS) {
            cut = halve_long_edges(mesh, longest);
        }
    }

    math::vec2 wordmark_size(f32 width) noexcept {
        if (!(width >= WIDTH_STEP)) {
            return math::vec2(0.0f, 0.0f);
        }
        const f32 drawn = std::floor(std::min(width, ICON_MAX_PIXEL_SIZE) / WIDTH_STEP) * WIDTH_STEP;
        return math::vec2(drawn, std::round(drawn * WORDMARK_BOX.y / WORDMARK_BOX.x));
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // wordmark

    wordmark::wordmark() = default;

    wordmark::~wordmark() = default;

    u32 wordmark::draw(const painter &paint, const math::vec2 &position, f32 width) {
        ImDrawList *drawList = paint.draw_list();
        const math::vec2 size = wordmark_size(width);
        if (drawList == nullptr || !(size.x > 0.0f)) {
            return 0;
        }
        const token_set &tokens = paint.tokens();
        // The registry centres a drawing in a square as wide as it is, so the square starts above the wordmark.
        const math::vec2 corner(
          std::round(position.x),
          std::round(position.y - (size.x - size.x * WORDMARK_BOX.y / WORDMARK_BOX.x) * 0.5f)
        );
        icon_registry &icons = require_kit().icons();
        u32 written = icons.draw(*drawList, LETTERS_ICON, corner, size.x, wordmark_ink(tokens), tokens);

        if (mFlameSize != size.x) {
            mFlame = flame_mesh(*drawList, tokens, size.x);
            const f32 unit = size.x / WORDMARK_BOX.x;
            split_long_edges(mFlame, WORDMARK_FLAME_EDGE * unit);
            const math::vec2 box(0.0f, (size.x - WORDMARK_BOX.y * unit) * 0.5f);
            mColours.clear();
            mColours.reserve(mFlame.points.size());
            for (usize index = 0; index < mFlame.points.size(); ++index) {
                const theme_colour colour = flame_colour((mFlame.points[index] - box) / unit);
                mColours.push_back(IM_COL32(colour.r, colour.g, colour.b, mFlame.coverage[index]));
            }
            // A registry without the flame's icon gives nothing to keep: the next frame asks again.
            mFlameSize = mFlame.triangles.empty() ? 0.0f : size.x;
        }
        if (mFlame.triangles.empty()) {
            return written;
        }
        drawList->PrimReserve(static_cast<int>(mFlame.triangles.size()), static_cast<int>(mFlame.points.size()));
        const u32 base = drawList->_VtxCurrentIdx;
        // Read every time, not kept: the place of the atlas's white pixel moves when the fonts are built again.
        const ImVec2 uv = drawList->_Data->TexUvWhitePixel;
        for (const u32 index : mFlame.triangles) {
            drawList->PrimWriteIdx(static_cast<ImDrawIdx>(base + index));
        }
        for (usize index = 0; index < mFlame.points.size(); ++index) {
            const math::vec2 &point = mFlame.points[index];
            drawList->PrimWriteVtx(ImVec2(corner.x + point.x, corner.y + point.y), uv, mColours[index]);
        }
        written += static_cast<u32>(mFlame.points.size());
        return written;
    }
}
