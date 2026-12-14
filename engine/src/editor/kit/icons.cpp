#include "conjure/editor/kit/icons.h"

#include "editor/kit/builtin_icon_data.h"
#include "editor/kit/icon_fill.h"

#include "conjure/editor/log_category.h"

#include "conjure/core/log.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <cmath>
#include <format>
#include <numbers>
#include <optional>
#include <utility>

// The icon registry and its mesh cache (docs/design/04b_editor_widget_kit.md 3.16.6). A mesh is what ImGui's own
// anti-aliased fill and stroke tessellation produces for the flattened icon in a scratch draw list at the origin, in
// white with the opacity in the alpha: a draw copies it with a whole-pixel offset (so the anti-aliasing fringes stay
// exact) and each run's colour. The mesh holds atlas coordinates (the white pixel, the baked line texture), so it is
// rebuilt when the target draw list's atlas changes. A fill with holes is planned by icon_fill.h and written here in
// the layout ImGui's own anti-aliased concave fill writes.

namespace conjure::editor::kit {

    namespace {

        /*-------------------------------------------------------------------*/
        // Constants

        // Points closer than this in pixels are one point: ImGui gives a zero-length edge no normal, which doubles the
        // offset of a stroke (and of a fill's fringe) at its ends.
        constexpr f32 SAME_POINT = 1.0e-3f;

        // A cubic is cut into at most this many chords (ICON_FLATTEN_TOLERANCE says what that keeps).
        constexpr f32 MAX_CUBIC_SEGMENTS = 64.0f;

        // SVG's initial stroke-miterlimit: a miter longer than this many stroke widths is drawn as a bevel.
        constexpr f32 MITER_LIMIT = 4.0f;

        // Below this cosine of half its turn a join turns back on itself: the stroke ends there and starts again.
        constexpr f32 TURN_BACK_COSINE = 1.0e-3f;

        // A bevel's two points sit at most this share of a neighbouring segment from their vertex, so the points of
        // two joins never meet.
        constexpr f32 MAX_BEVEL_SHARE = 0.4f;

        // ImGui's clamp of an averaged fill normal (IM_FIXNORMAL2F in imgui_draw.cpp): a normal whose squared length is
        // above the first is divided by that squared length, which scales it by no more than the second.
        constexpr f32 MIN_NORMAL_LENGTH_SQUARED = 0.000001f;
        constexpr f32 MAX_NORMAL_SCALE = 100.0f;

        // A disc (a round cap or join) never has fewer sides than this. ICON_FLATTEN_TOLERANCE alone would give a disc
        // of one or two pixels' radius five to seven sides (ImGui's own circles four to six: a dot drawn as a
        // diamond), and ImGui's fringe, pushed out along each corner's normal, shows those corners plainly; with
        // twelve, the fringe of a disc of one pixel radius stays within about 1/20 px of round.
        constexpr f32 MIN_DISC_SIDES = 12.0f;

        // ImGui's own limit for a circle (IM_DRAWLIST_CIRCLE_AUTO_SEGMENT_MAX). The widest stroke an icon may have at
        // ICON_MAX_PIXEL_SIZE needs about a hundred sides, so this only guards the conversion.
        constexpr f32 MAX_DISC_SIDES = 512.0f;

        // The smallest radius a disc is drawn at. ImGui strokes a line thinner than a pixel one pixel wide and drops a
        // circle of a smaller radius, so without it the caps and joins of so thin a stroke, and its dots, would vanish.
        constexpr f32 MIN_DISC_RADIUS = 0.5f;

        /*-------------------------------------------------------------------*/
        // Types

        // The drawable part of one element (its fill or its stroke) inside a mesh.
        struct mesh_run {
            icon_paint paint = {};
            u32 vertexStart = 0;
            u32 vertexCount = 0;
        };

        struct icon_mesh {
            std::string name = {};
            f32 pixelSize = 0.0f;
            ImVec2 whitePixel = ImVec2(0.0f, 0.0f);     // the atlas coordinates the mesh was built against
            ImVec4 lineTexture = ImVec4(0.0f, 0.0f, 0.0f, 0.0f);
            std::vector<ImDrawVert> vertices = {};
            std::vector<ImDrawIdx> indices = {};
            std::vector<mesh_run> runs = {};
            bool refused = false;                       // beyond the mesh limits at this size: a crossed box instead
        };

        /// <summary>
        /// The points of one flattened subpath in pixels, whether it was closed, and whether anything was drawn after
        /// its moveto.
        /// </summary>
        struct flat_subpath {
            std::vector<ImVec2> points = {};
            bool closed = false;
            bool drawn = false;                         // a segment or a closepath followed the moveto
        };

        /// <summary>
        /// A stroke's look in pixels.
        /// </summary>
        struct stroke_style {
            f32 width = 0.0f;
            icon_line_cap cap = icon_line_cap::BUTT;
            icon_line_join join = icon_line_join::MITER;
            ImU32 colour = 0;
        };

        /// <summary>
        /// How a stroke is drawn through one vertex.
        /// </summary>
        enum class join_action : u8 {
            MITER = 0,          // the vertex as it is: ImGui's averaged normal is the miter
            BEVEL,              // two points replace the vertex, so the outline cuts the corner
            BREAK               // the stroke turns back on itself: the polyline ends at the vertex and starts again
        };

        struct vertex_join {
            join_action action = join_action::MITER;
            ImVec2 incoming = ImVec2(0.0f, 0.0f);       // the unit direction of the segment that ends at the vertex
            ImVec2 outgoing = ImVec2(0.0f, 0.0f);       // the unit direction of the segment that starts there
            f32 inset = 0.0f;                           // BEVEL: how far along each segment its two points sit
            bool disc = false;                          // a round join: a disc covers the vertex
        };

        /*-------------------------------------------------------------------*/
        // Small helpers

        [[nodiscard]] ImU32 white_with_alpha(f32 opacity) noexcept {
            const f32 alpha = std::clamp(opacity, 0.0f, 1.0f) * 255.0f;
            return IM_COL32(255, 255, 255, static_cast<u32>(std::lround(alpha)));
        }

        [[nodiscard]] ImU32 icons_to_imcolour(const theme_colour &colour) noexcept {
            return IM_COL32(colour.r, colour.g, colour.b, colour.a);
        }

        [[nodiscard]] f32 length_of(const ImVec2 &vector) noexcept {
            return std::sqrt(vector.x * vector.x + vector.y * vector.y);
        }

        void push_distinct(std::vector<ImVec2> &points, const ImVec2 &point) {
            if (!points.empty() && length_of(point - points.back()) < SAME_POINT) {
                return;
            }
            points.push_back(point);
        }

        [[nodiscard]] bool within_mesh_limit(const ImDrawList &drawList) noexcept {
            return static_cast<usize>(drawList.VtxBuffer.Size) <= ICON_MAX_MESH_VERTICES;
        }

        /// <summary>
        /// Twice the signed area of a polygon in pixels: positive when it runs clockwise on screen (y down). Fewer
        /// than three points enclose no area, so the answer is 0 and no point is read.
        /// </summary>
        [[nodiscard]] f32 signed_area(const std::vector<ImVec2> &points) noexcept {
            if (points.size() < 3) {
                return 0.0f;
            }
            f32 sum = 0.0f;
            const ImVec2 origin = points.front();
            for (usize index = 1; index + 1 < points.size(); ++index) {
                const ImVec2 from = points[index] - origin;
                const ImVec2 to = points[index + 1] - origin;
                sum += from.x * to.y - to.x * from.y;
            }
            return sum;
        }

        /// <summary>
        /// The chords a cubic needs by Wang's formula (ceil(sqrt(0.75 x the largest second difference / tolerance))),
        /// clamped as a float first, so no huge or NaN value reaches the conversion.
        /// </summary>
        [[nodiscard]] i32 cubic_segments(f32 largestDifference) noexcept {
            const f32 wanted = std::ceil(std::sqrt(0.75f * largestDifference / ICON_FLATTEN_TOLERANCE));
            if (!(wanted > 1.0f)) {
                return 1;
            }
            return static_cast<i32>(std::min(wanted, MAX_CUBIC_SEGMENTS));
        }

        /// <summary>
        /// The sides of a disc of 'radius' pixels: enough that no side strays more than ICON_FLATTEN_TOLERANCE from the
        /// circle, as a flattened curve does not, and never fewer than MIN_DISC_SIDES. Rounded up to a multiple of
        /// four, so the disc is symmetric about both axes and reaches exactly 'radius' along them (the round cap of a
        /// level or upright stroke ends where its width says). Clamped as a float before the conversion.
        /// </summary>
        [[nodiscard]] i32 disc_sides(f32 radius) noexcept {
            f32 wanted = MIN_DISC_SIDES;
            if (radius > ICON_FLATTEN_TOLERANCE) {
                // A side of a regular polygon of n sides strays radius x (1 - cos(pi / n)) from the circle.
                const f32 halfAngle = std::acos(1.0f - ICON_FLATTEN_TOLERANCE / radius);
                wanted = std::max(wanted, std::ceil(std::numbers::pi_v<f32> / halfAngle));
            }
            const i32 sides = static_cast<i32>(std::min(wanted, MAX_DISC_SIDES));
            return (sides + 3) / 4 * 4;
        }

        /// <summary>
        /// A filled disc for a round cap or join: a regular polygon of disc_sides() sides, never smaller than
        /// MIN_DISC_RADIUS, starting on the positive x axis.
        /// </summary>
        void add_disc(ImDrawList &drawList, const ImVec2 &centre, f32 radius, ImU32 colour) {
            const f32 drawnRadius = std::max(radius, MIN_DISC_RADIUS);
            drawList.AddCircleFilled(centre, drawnRadius, colour, disc_sides(drawnRadius));
        }

        /*-------------------------------------------------------------------*/
        // Flattening and dashes

        /// <summary>
        /// Flattens an element's path into subpaths in pixels, without repeated points. A drawing command after a
        /// CLOSE starts a new subpath where the closed one started (SVG 1.1, 8.3.3). A subpath that is only a moveto
        /// is left out: it is neither filled nor stroked (SVG 1.1, 11.4), as browsers draw it. One whose segments or
        /// closepath go nowhere stays, as a single point.
        /// </summary>
        [[nodiscard]] std::vector<flat_subpath> flatten(
          const std::vector<icon_command> &commands,
          const math::vec2 &scale,
          const math::vec2 &offset
        ) {
            std::vector<flat_subpath> subpaths = {};
            ImVec2 current(0.0f, 0.0f);
            const auto to_pixels = [&](const math::vec2 &point) noexcept {
                return ImVec2(point.x * scale.x + offset.x, point.y * scale.y + offset.y);
            };
            const auto open_subpath = [&]() {
                if (subpaths.empty() || subpaths.back().closed) {
                    subpaths.emplace_back();
                    subpaths.back().points.push_back(current);
                }
            };
            for (const icon_command &command : commands) {
                switch (command.kind) {
                    case icon_command_kind::MOVE:
                        subpaths.emplace_back();
                        current = to_pixels(command.points[0]);
                        subpaths.back().points.push_back(current);
                        break;
                    case icon_command_kind::LINE:
                        open_subpath();
                        subpaths.back().drawn = true;
                        current = to_pixels(command.points[0]);
                        push_distinct(subpaths.back().points, current);
                        break;
                    case icon_command_kind::CUBIC: {
                        open_subpath();
                        subpaths.back().drawn = true;
                        const ImVec2 start = current;
                        const ImVec2 first = to_pixels(command.points[0]);
                        const ImVec2 second = to_pixels(command.points[1]);
                        const ImVec2 end = to_pixels(command.points[2]);
                        const f32 largest = std::max(
                          length_of(start - first * 2.0f + second),
                          length_of(first - second * 2.0f + end)
                        );
                        const i32 segments = cubic_segments(largest);
                        for (i32 segment = 1; segment <= segments; ++segment) {
                            const f32 t = static_cast<f32>(segment) / static_cast<f32>(segments);
                            const f32 u = 1.0f - t;
                            const ImVec2 point = start * (u * u * u) + first * (3.0f * u * u * t) +
                              second * (3.0f * u * t * t) + end * (t * t * t);
                            push_distinct(subpaths.back().points, point);
                        }
                        current = end;
                        break;
                    }
                    case icon_command_kind::CLOSE:
                        if (!subpaths.empty()) {
                            subpaths.back().closed = true;
                            subpaths.back().drawn = true;
                            current = subpaths.back().points.front();
                        }
                        break;
                }
            }
            std::erase_if(subpaths, [](const flat_subpath &subpath) {
                return !subpath.drawn;
            });
            // A closed subpath whose last point repeats its first draws that point once.
            for (flat_subpath &subpath : subpaths) {
                if (subpath.closed && subpath.points.size() > 1 &&
                    length_of(subpath.points.back() - subpath.points.front()) < SAME_POINT) {
                    subpath.points.pop_back();
                }
            }
            return subpaths;
        }

        /// <summary>
        /// The dashes of a polyline: the pieces that are on under a dash pattern (in viewBox units, times
        /// 'patternScale'), starting with a dash. A zero-length dash is one point, which round and square caps show;
        /// a zero-length subpath is one such dash (SVG 2's dash positions give it the single dash from 0 to 0).
        /// Nullopt when the pattern would cut the polyline into more than ICON_MAX_DASHES dashes: a pattern that fine
        /// cannot be seen, and the caller strokes the polyline solid.
        /// </summary>
        [[nodiscard]] std::optional<std::vector<std::vector<ImVec2>>> dash_polyline(
          const std::vector<ImVec2> &points,
          bool closed,
          const std::vector<f32> &pattern,
          f32 patternScale
        ) {
            std::vector<std::vector<ImVec2>> dashes = {};
            if (points.empty() || pattern.empty()) {
                return dashes;
            }
            if (points.size() == 1) {
                dashes.push_back(points);
                return dashes;
            }
            std::vector<ImVec2> polyline = points;
            if (closed) {
                polyline.push_back(points.front());
            }
            usize patternIndex = 0;
            usize dashCount = 1;
            f32 remaining = pattern[0] * patternScale;      // what is left of the current dash or gap
            bool on = true;
            std::vector<ImVec2> currentDash = {polyline.front()};
            for (usize index = 0; index + 1 < polyline.size(); ++index) {
                const ImVec2 from = polyline[index];
                const ImVec2 delta = polyline[index + 1] - from;
                const f32 length = length_of(delta);
                // Walked by the distance along the segment rather than by subtracting steps from what is left of it,
                // so a long segment cannot stall on a step below its float spacing. Every pass ends a dash or a gap,
                // and the dashes are counted, so the walk ends even for a length that is not finite.
                f32 travelled = 0.0f;
                while (remaining < length - travelled) {
                    travelled += remaining;
                    const ImVec2 point = from + delta * (travelled / length);
                    if (on) {
                        push_distinct(currentDash, point);
                        dashes.push_back(std::move(currentDash));
                        currentDash = {};
                    } else {
                        ++dashCount;
                        if (dashCount > ICON_MAX_DASHES) {
                            return std::nullopt;
                        }
                        currentDash.assign(1, point);
                    }
                    on = !on;
                    patternIndex = (patternIndex + 1) % pattern.size();
                    remaining = pattern[patternIndex] * patternScale;
                }
                remaining -= length - travelled;
                if (on) {
                    push_distinct(currentDash, polyline[index + 1]);
                }
            }
            if (on && !currentDash.empty()) {
                dashes.push_back(std::move(currentDash));
            }
            return dashes;
        }

        /*-------------------------------------------------------------------*/
        // Strokes

        /// <summary>
        /// How a stroke of half width 'half' goes through 'vertex' between its neighbours under a join: the miter where
        /// SVG draws one (within the miter limit) or where the join's own shape differs from it by no more than the
        /// flattening tolerance (a flattened curve), otherwise a bevel (with a disc for a round join), and a break
        /// where the stroke turns back on itself.
        /// </summary>
        [[nodiscard]] vertex_join join_at(
          const ImVec2 &previous,
          const ImVec2 &vertex,
          const ImVec2 &next,
          f32 half,
          icon_line_join join
        ) noexcept {
            vertex_join result = {};
            const ImVec2 into = vertex - previous;
            const ImVec2 outOf = next - vertex;
            const f32 intoLength = length_of(into);
            const f32 outLength = length_of(outOf);
            if (!(intoLength > 0.0f) || !(outLength > 0.0f)) {
                return result;
            }
            result.incoming = into * (1.0f / intoLength);
            result.outgoing = outOf * (1.0f / outLength);
            const f32 turnCosine = std::clamp(
              result.incoming.x * result.outgoing.x + result.incoming.y * result.outgoing.y,
              -1.0f,
              1.0f
            );
            // The cosine and sine of half the turn: the miter reaches half / halfCosine from the vertex, the bevel's
            // edge half x halfCosine.
            const f32 halfCosine = std::sqrt((1.0f + turnCosine) * 0.5f);
            const f32 halfSine = std::sqrt((1.0f - turnCosine) * 0.5f);
            if (halfCosine < TURN_BACK_COSINE) {
                result.action = join_action::BREAK;
                result.disc = join == icon_line_join::ROUND;
                return result;
            }
            const f32 miter = half / halfCosine;
            bool cut = false;
            switch (join) {
                case icon_line_join::MITER:
                    cut = miter > half * MITER_LIMIT;
                    break;
                case icon_line_join::BEVEL:
                    cut = miter - half * halfCosine > ICON_FLATTEN_TOLERANCE;
                    break;
                case icon_line_join::ROUND:
                    cut = miter - half > ICON_FLATTEN_TOLERANCE;
                    result.disc = cut;
                    break;
            }
            if (!cut) {
                return result;
            }
            // The points vertex - inset x incoming and vertex + inset x outgoing make a short edge parallel to the
            // bevel's, which ImGui's offset by half puts exactly on it when inset = half x tan(turn / 4). Short
            // segments keep their points apart, and the corner then sits a little further out.
            result.action = join_action::BEVEL;
            const f32 inset = half * halfSine / (1.0f + halfCosine);
            result.inset = std::min(inset, MAX_BEVEL_SHARE * std::min(intoLength, outLength));
            return result;
        }

        void append_vertex(std::vector<ImVec2> &polyline, const ImVec2 &vertex, const vertex_join &join) {
            if (join.action != join_action::BEVEL) {
                polyline.push_back(vertex);
                return;
            }
            polyline.push_back(vertex - join.incoming * join.inset);
            polyline.push_back(vertex + join.outgoing * join.inset);
        }

        /// <summary>
        /// Strokes one open or closed polyline with ImGui's anti-aliased polyline, its joins as join_at() says, discs
        /// for round joins and caps, and square caps as the ends pushed out by half the width. A single point is a
        /// zero-length subpath, open ("M5 5 L5 5") or closed ("M5 5 z"), and shows only its caps (SVG 1.1, 11.4).
        /// False when the list grew past ICON_MAX_MESH_VERTICES.
        /// </summary>
        [[nodiscard]] bool stroke_polyline(
          ImDrawList &drawList,
          std::vector<ImVec2> points,
          bool closed,
          const stroke_style &style
        ) {
            if (points.empty() || !(style.width > 0.0f)) {
                return true;
            }
            const f32 half = style.width * 0.5f;
            if (points.size() == 1) {
                const ImVec2 point = points.front();
                if (style.cap == icon_line_cap::ROUND) {
                    add_disc(drawList, point, half, style.colour);
                } else if (style.cap == icon_line_cap::SQUARE) {
                    drawList.AddRectFilled(point - ImVec2(half, half), point + ImVec2(half, half), style.colour);
                }
                return within_mesh_limit(drawList);
            }
            if (!closed && style.cap == icon_line_cap::SQUARE) {
                const auto extend = [half](ImVec2 &end, const ImVec2 &neighbour) noexcept {
                    const ImVec2 direction = end - neighbour;
                    const f32 length = length_of(direction);
                    if (length > 0.0f) {
                        end += direction * (half / length);
                    }
                };
                extend(points.front(), points[1]);
                extend(points.back(), points[points.size() - 2]);
            }

            // The joins of every vertex (the ends of an open polyline have none) and the first break.
            const usize count = points.size();
            std::vector<vertex_join> joins(count);
            usize firstBreak = count;
            for (usize index = 0; index < count; ++index) {
                if (!closed && (index == 0 || index + 1 == count)) {
                    continue;
                }
                const ImVec2 &previous = points[(index + count - 1) % count];
                const ImVec2 &next = points[(index + 1) % count];
                joins[index] = join_at(previous, points[index], next, half, style.join);
                if (joins[index].action == join_action::BREAK && firstBreak == count) {
                    firstBreak = index;
                }
            }

            if (closed && firstBreak == count) {
                std::vector<ImVec2> loop = {};
                for (usize index = 0; index < count; ++index) {
                    append_vertex(loop, points[index], joins[index]);
                }
                drawList.AddPolyline(
                  loop.data(),
                  static_cast<int>(loop.size()),
                  style.colour,
                  ImDrawFlags_Closed,
                  style.width
                );
            } else {
                // Open: from the first point to the last. Closed with a break: from the break around to it again.
                // Each break ends one open piece and starts the next.
                const usize start = closed ? firstBreak : 0;
                const usize steps = closed ? count + 1 : count;
                std::vector<ImVec2> piece = {points[start]};
                for (usize step = 1; step < steps; ++step) {
                    const usize index = (start + step) % count;
                    const bool last = step + 1 == steps;
                    if (!last && joins[index].action != join_action::BREAK) {
                        append_vertex(piece, points[index], joins[index]);
                        continue;
                    }
                    piece.push_back(points[index]);
                    drawList.AddPolyline(
                      piece.data(),
                      static_cast<int>(piece.size()),
                      style.colour,
                      ImDrawFlags_None,
                      style.width
                    );
                    if (!within_mesh_limit(drawList)) {
                        return false;
                    }
                    piece.assign(1, points[index]);
                }
            }
            if (!within_mesh_limit(drawList)) {
                return false;
            }

            for (usize index = 0; index < count; ++index) {
                if (!joins[index].disc) {
                    continue;
                }
                add_disc(drawList, points[index], half, style.colour);
                if (!within_mesh_limit(drawList)) {
                    return false;
                }
            }
            if (!closed && style.cap == icon_line_cap::ROUND) {
                add_disc(drawList, points.front(), half, style.colour);
                add_disc(drawList, points.back(), half, style.colour);
            }
            return within_mesh_limit(drawList);
        }

        /*-------------------------------------------------------------------*/
        // Fills

        /// <summary>
        /// Fills one subpath on its own with ImGui's anti-aliased concave fill; false when the list grew past
        /// ICON_MAX_MESH_VERTICES.
        /// </summary>
        [[nodiscard]] bool fill_subpath(ImDrawList &scratch, const std::vector<ImVec2> &points, ImU32 colour) {
            // ImGui's anti-aliased fill puts its fringe outside a clockwise polygon only (imgui.h: counter-clockwise
            // shapes get inward anti-aliasing), so a counter-clockwise subpath is filled reversed.
            std::vector<ImVec2> outline = points;
            if (signed_area(outline) < 0.0f) {
                std::reverse(outline.begin(), outline.end());
            }
            scratch.AddConcavePolyFilled(outline.data(), static_cast<int>(outline.size()), colour);
            return within_mesh_limit(scratch);
        }

        /// <summary>
        /// Fills every subpath of three or more points on its own, in order: their union.
        /// </summary>
        [[nodiscard]] bool fill_each_subpath(
          ImDrawList &scratch,
          const std::vector<flat_subpath> &subpaths,
          ImU32 colour
        ) {
            for (const flat_subpath &subpath : subpaths) {
                if (subpath.points.size() < 3) {
                    continue;
                }
                if (!fill_subpath(scratch, subpath.points, colour)) {
                    return false;
                }
            }
            return true;
        }

        /// <summary>
        /// Writes a planned group in ImGui's own layout for a concave fill: with ImDrawListFlags_AntiAliasedFill an
        /// inner and an outer vertex per point, half the fringe either side of it along the averaged normal of its
        /// edges (clamped as ImGui clamps it), the group's triangles over the inner vertices and two triangles of
        /// fringe per ring edge, which run outside the outer ring and into each hole; without it, one vertex per point
        /// and the triangles. The bridges between holes and outer only repeat indices and get no fringe.
        /// </summary>
        void emit_group(ImDrawList &scratch, const fill_group &group, ImU32 colour) {
            if ((colour & IM_COL32_A_MASK) == 0) {
                return;
            }
            const ImVec2 uv = scratch._Data->TexUvWhitePixel;
            const int pointCount = static_cast<int>(group.points.size());
            const int triangleIndices = static_cast<int>(group.triangles.size());
            const auto position = [&group](u32 index) noexcept {
                return ImVec2(group.points[index].x, group.points[index].y);
            };
            if ((scratch.Flags & ImDrawListFlags_AntiAliasedFill) == 0) {
                scratch.PrimReserve(triangleIndices, pointCount);
                const u32 base = scratch._VtxCurrentIdx;
                for (const u32 index : group.triangles) {
                    scratch.PrimWriteIdx(static_cast<ImDrawIdx>(base + index));
                }
                for (u32 index = 0; index < static_cast<u32>(pointCount); ++index) {
                    scratch.PrimWriteVtx(position(index), uv, colour);
                }
                return;
            }

            const f32 fringe = scratch._FringeScale;
            const ImU32 clear = colour & ~IM_COL32_A_MASK;
            scratch.PrimReserve(triangleIndices + pointCount * 6, pointCount * 2);
            const u32 inner = scratch._VtxCurrentIdx;
            const u32 outer = inner + 1;
            for (const u32 index : group.triangles) {
                scratch.PrimWriteIdx(static_cast<ImDrawIdx>(inner + (index << 1)));
            }
            std::vector<ImVec2> normals = {};
            u32 ringStart = 0;
            for (const u32 ringEnd : group.ringEnds) {
                const u32 count = ringEnd - ringStart;
                // The normal of each edge, from a point to the next: (dy, -dx) of its unit direction.
                normals.assign(count, ImVec2(0.0f, 0.0f));
                u32 from = count - 1;
                for (u32 to = 0; to < count; ++to) {
                    ImVec2 direction = position(ringStart + to) - position(ringStart + from);
                    const f32 lengthSquared = direction.x * direction.x + direction.y * direction.y;
                    if (lengthSquared > 0.0f) {
                        direction = direction * ImRsqrt(lengthSquared);
                    }
                    normals[from] = ImVec2(direction.y, -direction.x);
                    from = to;
                }
                from = count - 1;
                for (u32 to = 0; to < count; ++to) {
                    ImVec2 average = (normals[from] + normals[to]) * 0.5f;
                    const f32 lengthSquared = average.x * average.x + average.y * average.y;
                    if (lengthSquared > MIN_NORMAL_LENGTH_SQUARED) {
                        average = average * std::min(1.0f / lengthSquared, MAX_NORMAL_SCALE);
                    }
                    average = average * (fringe * 0.5f);
                    const ImVec2 point = position(ringStart + to);
                    scratch.PrimWriteVtx(point - average, uv, colour);
                    scratch.PrimWriteVtx(point + average, uv, clear);
                    const u32 fromInner = inner + ((ringStart + from) << 1);
                    const u32 toInner = inner + ((ringStart + to) << 1);
                    const u32 fromOuter = outer + ((ringStart + from) << 1);
                    const u32 toOuter = outer + ((ringStart + to) << 1);
                    scratch.PrimWriteIdx(static_cast<ImDrawIdx>(toInner));
                    scratch.PrimWriteIdx(static_cast<ImDrawIdx>(fromInner));
                    scratch.PrimWriteIdx(static_cast<ImDrawIdx>(fromOuter));
                    scratch.PrimWriteIdx(static_cast<ImDrawIdx>(fromOuter));
                    scratch.PrimWriteIdx(static_cast<ImDrawIdx>(toOuter));
                    scratch.PrimWriteIdx(static_cast<ImDrawIdx>(toInner));
                    from = to;
                }
                ringStart = ringEnd;
            }
        }

        /// <summary>
        /// Fills one element's subpaths as one region under its rule (icon_fill.h). An element with at most one subpath
        /// of three or more points, or whose plan has no hole, is filled subpath by subpath as ever; one with holes
        /// fills its hole-free outers so and its holed groups from their planned triangles. False when the list grew
        /// past ICON_MAX_MESH_VERTICES or the plan was refused (past the icon's budget, or no ear left).
        /// </summary>
        [[nodiscard]] bool fill_element(
          ImDrawList &scratch,
          const std::vector<flat_subpath> &subpaths,
          icon_fill_rule rule,
          ImU32 colour,
          fill_budget &budget
        ) {
            // Step 0: a single ring is drawn as before, spending nothing.
            const auto rings = std::count_if(subpaths.begin(), subpaths.end(), [](const flat_subpath &subpath) {
                return subpath.points.size() >= 3;
            });
            if (rings <= 1) {
                return fill_each_subpath(scratch, subpaths, colour);
            }
            std::vector<std::vector<math::vec2>> outlines(subpaths.size());
            for (usize index = 0; index < subpaths.size(); ++index) {
                for (const ImVec2 &point : subpaths[index].points) {
                    outlines[index].push_back(math::vec2(point.x, point.y));
                }
            }
            const fill_plan plan = plan_fill(outlines, rule, budget);
            if (plan.outcome == fill_outcome::REFUSED) {
                return false;
            }
            if (plan.outcome == fill_outcome::AS_BEFORE) {
                return fill_each_subpath(scratch, subpaths, colour);
            }
            usize own = 0;
            usize group = 0;
            for (usize index = 0; index < subpaths.size(); ++index) {
                if (own < plan.ownSubpaths.size() && plan.ownSubpaths[own] == index) {
                    ++own;
                    if (!fill_subpath(scratch, subpaths[index].points, colour)) {
                        return false;
                    }
                } else if (group < plan.groups.size() && plan.groups[group].outerSubpath == index) {
                    emit_group(scratch, plan.groups[group], colour);
                    ++group;
                    if (!within_mesh_limit(scratch)) {
                        return false;
                    }
                }
            }
            return true;
        }

        /*-------------------------------------------------------------------*/
        // Meshes

        /// <summary>
        /// Tessellates one element's fill and stroke into the scratch list and records their runs; false when the list
        /// grew past ICON_MAX_MESH_VERTICES or the fill's holes could not be planned within the icon's budget.
        /// </summary>
        [[nodiscard]] bool add_element(
          ImDrawList &scratch,
          const icon_element &element,
          const std::vector<flat_subpath> &subpaths,
          f32 unit,
          fill_budget &budget,
          std::vector<mesh_run> &runs
        ) {
            if (element.fill.kind != icon_paint_kind::NONE && element.fillOpacity > 0.0f) {
                const u32 start = static_cast<u32>(scratch.VtxBuffer.Size);
                if (!fill_element(scratch, subpaths, element.fillRule, white_with_alpha(element.fillOpacity), budget)) {
                    return false;
                }
                const u32 end = static_cast<u32>(scratch.VtxBuffer.Size);
                runs.push_back({element.fill, start, end - start});
            }

            const f32 width = element.strokeWidth * unit;
            if (element.stroke.kind == icon_paint_kind::NONE || !(element.strokeOpacity > 0.0f) || !(width > 0.0f)) {
                return true;
            }
            const stroke_style style{width, element.cap, element.join, white_with_alpha(element.strokeOpacity)};
            const u32 start = static_cast<u32>(scratch.VtxBuffer.Size);
            for (const flat_subpath &subpath : subpaths) {
                std::optional<std::vector<std::vector<ImVec2>>> dashes = std::nullopt;
                if (!element.dashes.empty()) {
                    dashes = dash_polyline(subpath.points, subpath.closed, element.dashes, unit);
                }
                // No pattern, or one too fine to see: the subpath is stroked solid.
                if (!dashes.has_value()) {
                    if (!stroke_polyline(scratch, subpath.points, subpath.closed, style)) {
                        return false;
                    }
                    continue;
                }
                for (std::vector<ImVec2> &dash : *dashes) {
                    if (!stroke_polyline(scratch, std::move(dash), false, style)) {
                        return false;
                    }
                }
            }
            const u32 end = static_cast<u32>(scratch.VtxBuffer.Size);
            runs.push_back({element.stroke, start, end - start});
            return true;
        }

        /// <summary>
        /// The mesh of an icon at a pixel size, built in a scratch draw list on the target's shared data. Refused (no
        /// vertices) when its outlines have more than ICON_MAX_MESH_POINTS points or its mesh more than
        /// ICON_MAX_MESH_VERTICES vertices; the points are counted before any tessellation, so a refused icon costs
        /// little.
        /// </summary>
        [[nodiscard]] icon_mesh build_mesh(
          const icon_definition &icon,
          std::string_view name,
          f32 pixelSize,
          ImDrawListSharedData *sharedData,
          ImTextureID texture
        ) {
            icon_mesh mesh = {};
            mesh.name = std::string(name);
            mesh.pixelSize = pixelSize;
            mesh.whitePixel = sharedData->TexUvWhitePixel;
            mesh.lineTexture = sharedData->TexUvLines != nullptr ? sharedData->TexUvLines[1] : ImVec4();

            // The viewBox fills the square uniformly and is centred along its shorter side.
            const f32 boxWidth = icon.viewBox.width();
            const f32 boxHeight = icon.viewBox.height();
            const f32 unit = pixelSize / std::max(boxWidth, boxHeight);
            const math::vec2 scale(unit, unit);
            const math::vec2 offset(
              -icon.viewBox.min.x * unit + (pixelSize - boxWidth * unit) * 0.5f,
              -icon.viewBox.min.y * unit + (pixelSize - boxHeight * unit) * 0.5f
            );

            std::vector<std::vector<flat_subpath>> outlines = {};
            outlines.reserve(icon.elements.size());
            usize points = 0;
            for (const icon_element &element : icon.elements) {
                outlines.push_back(flatten(element.path, scale, offset));
                for (const flat_subpath &subpath : outlines.back()) {
                    points += subpath.points.size();
                }
            }
            if (points > ICON_MAX_MESH_POINTS) {
                mesh.refused = true;
                return mesh;
            }

            ImDrawList scratch(sharedData);
            scratch._ResetForNewFrame();
            scratch.PushClipRect(ImVec2(-pixelSize, -pixelSize), ImVec2(pixelSize * 2.0f, pixelSize * 2.0f));
            scratch.PushTextureID(texture);
            // One budget for the hole work of the whole mesh, shared by its elements.
            fill_budget budget = {};
            for (usize index = 0; index < icon.elements.size(); ++index) {
                if (!add_element(scratch, icon.elements[index], outlines[index], unit, budget, mesh.runs)) {
                    mesh.runs.clear();
                    mesh.refused = true;
                    return mesh;
                }
            }
            // The vertex limit is half of what 16-bit indices reach and no single primitive here adds more than a few
            // thousand vertices, so the scratch list never starts a second vertex offset, which the copied indices
            // (all relative to the first vertex) could not follow.
            if (scratch._CmdHeader.VtxOffset != 0) {
                mesh.runs.clear();
                mesh.refused = true;
                return mesh;
            }
            mesh.vertices.assign(scratch.VtxBuffer.Data, scratch.VtxBuffer.Data + scratch.VtxBuffer.Size);
            mesh.indices.assign(scratch.IdxBuffer.Data, scratch.IdxBuffer.Data + scratch.IdxBuffer.Size);
            return mesh;
        }

        /// <summary>
        /// A crossed box in the error token over an icon's square, for an icon that cannot be drawn. Returns the
        /// vertices written.
        /// </summary>
        u32 draw_crossed_box(ImDrawList &drawList, const ImVec2 &origin, f32 pixelSize, const token_set &tokens) {
            const int before = drawList.VtxBuffer.Size;
            const ImU32 error = icons_to_imcolour(tokens.colour(colour_token::ERR));
            const ImVec2 corner = origin + ImVec2(pixelSize, pixelSize);
            drawList.AddRect(origin + ImVec2(0.5f, 0.5f), corner - ImVec2(0.5f, 0.5f), error);
            drawList.AddLine(origin + ImVec2(0.5f, 0.5f), corner - ImVec2(0.5f, 0.5f), error);
            drawList.AddLine(ImVec2(corner.x - 0.5f, origin.y + 0.5f), ImVec2(origin.x + 0.5f, corner.y - 0.5f), error);
            return static_cast<u32>(drawList.VtxBuffer.Size - before);
        }
    }

    /// <summary>
    /// The flattened meshes by icon and pixel size.
    /// </summary>
    struct icon_mesh_cache {
        std::vector<icon_mesh> meshes = {};
    };

    /*===========================================================================*/
    /*===========================================================================*/
    // Built-in names

    std::span<const std::string_view> builtin_icon_names() noexcept {
        return builtin_icon_data::names();
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // icon_registry

    icon_registry::icon_registry() :
        mCache(std::make_unique<icon_mesh_cache>()) {}

    icon_registry::~icon_registry() = default;

    usize icon_registry::register_builtins() {
        usize registered = 0;
        for (const builtin_icon_data::icon_file &file : builtin_icon_data::files()) {
            const std::string_view text(reinterpret_cast<const char *>(file.svg.data()), file.svg.size());
            const core::result<void> added = add(file.name, text);
            if (!added.has_value()) {
                // A broken built-in is a defect of the build: the kit tests parse every one.
                CONJURE_LOG_ERROR(LOG_EDITOR, "built-in icon {}: {}", file.name, added.get_error().message());
                continue;
            }
            ++registered;
        }
        return registered;
    }

    core::result<void> icon_registry::add(std::string_view name, std::string_view svg) {
        if (name.empty()) {
            return core::error(core::error_code::INVALID_ARGUMENT, "an icon needs a name");
        }
        if (find_entry(name) != nullptr) {
            return core::error(
              core::error_code::ALREADY_EXISTS,
              std::format("the icon '{}' is already registered", name)
            );
        }
        icon_parse_result parsed = parse_icon_svg(svg);
        if (!parsed.ok()) {
            std::string message = std::format("the icon '{}' is not in the supported SVG subset:", name);
            for (const icon_problem &problem : parsed.problems) {
                message += std::format(" {};", to_string(problem));
            }
            message.pop_back();
            return core::error(core::error_code::INVALID_ARGUMENT, std::move(message));
        }
        mIcons.push_back({std::string(name), std::move(parsed.value)});
        return core::result<void>::success();
    }

    bool icon_registry::remove(std::string_view name) {
        const auto found = std::find_if(mIcons.begin(), mIcons.end(), [name](const entry &candidate) {
            return candidate.name == name;
        });
        if (found == mIcons.end()) {
            return false;
        }
        mIcons.erase(found);
        std::erase_if(mCache->meshes, [name](const icon_mesh &mesh) {
            return mesh.name == name;
        });
        return true;
    }

    const icon_definition *icon_registry::find(std::string_view name) const noexcept {
        const entry *found = find_entry(name);
        return found != nullptr ? &found->icon : nullptr;
    }

    u32 icon_registry::draw(
      ImDrawList &drawList,
      std::string_view name,
      const math::vec2 &position,
      f32 pixelSize,
      const theme_colour &colour,
      const token_set &tokens,
      icon_tint tint
    ) {
        // Written so that a NaN size fails too.
        if (!(pixelSize > 0.0f) || !(pixelSize <= ICON_MAX_PIXEL_SIZE)) {
            return 0;
        }
        const ImVec2 origin(std::round(position.x), std::round(position.y));
        const entry *found = find_entry(name);
        if (found == nullptr) {
            // A crossed box in the error colour, so a missing icon is seen, and one warning per name.
            const bool warned = std::find(mWarnedMissing.begin(), mWarnedMissing.end(), name) != mWarnedMissing.end();
            if (!warned) {
                mWarnedMissing.emplace_back(name);
                CONJURE_LOG_WARN(LOG_EDITOR, "the icon '{}' is not registered; a crossed box is drawn instead", name);
            }
            return draw_crossed_box(drawList, origin, pixelSize, tokens);
        }

        // The cached mesh, rebuilt in place when the atlas moved under it.
        ImDrawListSharedData *sharedData = drawList._Data;
        const ImVec4 lineTexture = sharedData->TexUvLines != nullptr ? sharedData->TexUvLines[1] : ImVec4();
        icon_mesh *mesh = nullptr;
        for (icon_mesh &candidate : mCache->meshes) {
            if (candidate.name == name && candidate.pixelSize == pixelSize) {
                mesh = &candidate;
                break;
            }
        }
        const bool stale = mesh != nullptr &&
          (mesh->whitePixel.x != sharedData->TexUvWhitePixel.x || mesh->whitePixel.y != sharedData->TexUvWhitePixel.y ||
           mesh->lineTexture.x != lineTexture.x || mesh->lineTexture.y != lineTexture.y ||
           mesh->lineTexture.z != lineTexture.z || mesh->lineTexture.w != lineTexture.w);
        if (mesh == nullptr || stale) {
            icon_mesh built = build_mesh(found->icon, name, pixelSize, sharedData, drawList._CmdHeader.TextureId);
            if (built.refused) {
                CONJURE_LOG_WARN(
                  LOG_EDITOR,
                  "the icon '{}' is too complex to draw at {} px (over {} points or {} vertices, or holes past {} "
                  "steps of work or that cannot be cut into triangles); a crossed box is drawn instead",
                  name,
                  pixelSize,
                  ICON_MAX_MESH_POINTS,
                  ICON_MAX_MESH_VERTICES,
                  ICON_FILL_WORK_BUDGET
                );
            }
            if (mesh != nullptr) {
                *mesh = std::move(built);
            } else {
                mCache->meshes.push_back(std::move(built));
                mesh = &mCache->meshes.back();
            }
        }
        if (mesh->refused) {
            return draw_crossed_box(drawList, origin, pixelSize, tokens);
        }
        if (mesh->vertices.empty()) {
            return 0;
        }

        drawList.PrimReserve(static_cast<int>(mesh->indices.size()), static_cast<int>(mesh->vertices.size()));
        const u32 base = drawList._VtxCurrentIdx;
        for (const ImDrawIdx index : mesh->indices) {
            drawList.PrimWriteIdx(static_cast<ImDrawIdx>(base + index));
        }
        for (const mesh_run &run : mesh->runs) {
            theme_colour paint = colour;
            if (tint == icon_tint::OWN && run.paint.kind == icon_paint_kind::TOKEN) {
                paint = tokens.colour(run.paint.token);
            } else if (tint == icon_tint::OWN && run.paint.kind == icon_paint_kind::LITERAL) {
                paint = run.paint.literal;
            }
            for (u32 vertex = run.vertexStart; vertex < run.vertexStart + run.vertexCount; ++vertex) {
                const ImDrawVert &source = mesh->vertices[vertex];
                const u32 coverage = (source.col >> IM_COL32_A_SHIFT) & 0xFFu;
                const u32 alpha = (static_cast<u32>(paint.a) * coverage + 127u) / 255u;
                drawList.PrimWriteVtx(source.pos + origin, source.uv, IM_COL32(paint.r, paint.g, paint.b, alpha));
            }
        }
        return static_cast<u32>(mesh->vertices.size());
    }

    void icon_registry::drop_meshes() noexcept {
        mCache->meshes.clear();
    }

    usize icon_registry::cached_meshes() const noexcept {
        return mCache->meshes.size();
    }

    const icon_registry::entry *icon_registry::find_entry(std::string_view name) const noexcept {
        for (const entry &candidate : mIcons) {
            if (candidate.name == name) {
                return &candidate;
            }
        }
        return nullptr;
    }
}
