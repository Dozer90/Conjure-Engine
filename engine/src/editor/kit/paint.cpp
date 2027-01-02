#include "conjure/editor/kit/paint.h"

#include "conjure/editor/kit/kit_context.h"
#include "conjure/editor/kit/widget.h"
#include "editor/kit/typography.h"

#include "conjure/core/assert.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <numbers>
#include <span>
#include <utility>

// The painter and the chrome fills (docs/design/04b_editor_widget_kit.md 3.16.4). The gradient code is the one the
// theme applier drew chrome fills with (04_editor.md 3.15); theme_applier's fill_theme_rect now calls it here.

namespace conjure::editor::kit {

    namespace {

        [[nodiscard]] ImU32 to_imcolour(const theme_colour &colour) noexcept {
            return IM_COL32(colour.r, colour.g, colour.b, colour.a);
        }

        [[nodiscard]] ImVec2 to_imvec(const math::vec2 &value) noexcept {
            return ImVec2(value.x, value.y);
        }

        [[nodiscard]] ImDrawFlags corner_draw_flags(corner_flags corners) noexcept {
            ImDrawFlags flags = ImDrawFlags_None;
            if ((corners & corner_flags::TOP_LEFT) == corner_flags::TOP_LEFT) {
                flags |= ImDrawFlags_RoundCornersTopLeft;
            }
            if ((corners & corner_flags::TOP_RIGHT) == corner_flags::TOP_RIGHT) {
                flags |= ImDrawFlags_RoundCornersTopRight;
            }
            if ((corners & corner_flags::BOTTOM_LEFT) == corner_flags::BOTTOM_LEFT) {
                flags |= ImDrawFlags_RoundCornersBottomLeft;
            }
            if ((corners & corner_flags::BOTTOM_RIGHT) == corner_flags::BOTTOM_RIGHT) {
                flags |= ImDrawFlags_RoundCornersBottomRight;
            }
            return flags == ImDrawFlags_None ? ImDrawFlags_RoundCornersNone : flags;
        }

        [[nodiscard]] f32 positive_or(f32 value, f32 fallback) noexcept {
            return std::isfinite(value) && value > 0.0f ? value : fallback;
        }

        // ImDrawList::AddRect strokes the path through its corners moved half a pixel inwards (pixel centres), so the
        // painter hands it corners that much further out than the stroke's centre line.
        constexpr f32 ADD_RECT_INSET = 0.5f;

        // The most dashes one edge of a dashed outline writes: far more than any display shows (a dash is at least a
        // pixel, and only the dashes inside the clip rectangle are written), so it only bounds a pathological clip.
        constexpr f64 MAX_DASHES_PER_EDGE = 32768.0;

        // How much wider than its rectangle a text may measure and still fit it. A rectangle made for a measured text
        // (a fitted button, a strip's slot, a status segment) comes out a few ulps narrower when its edges are float
        // screen coordinates and the advances are not dyadic (any UI scale but a power of two): at 2^14 px an ulp is a
        // thousandth of a pixel. A sixteenth of a pixel is far above that rounding and far below anything visible.
        constexpr f32 TEXT_FIT_TOLERANCE = 1.0f / 16.0f;

        /// <summary>
        /// Calls 'emit(start, end)' for every dash of one edge from 'begin' to 'end' whose period ('dash' then 'gap')
        /// starts at 'begin', leaving out the dashes wholly before 'visibleBegin' or after 'visibleEnd'. The dashes are
        /// counted, never stepped to, so a start far from the origin (where adding a pixel to a float changes nothing)
        /// still ends.
        /// </summary>
        template <typename EmitType>
        void for_each_dash(f32 begin, f32 end, f32 dash, f32 gap, f32 visibleBegin, f32 visibleEnd, EmitType &&emit) {
            const f64 from = std::max(static_cast<f64>(begin), static_cast<f64>(visibleBegin));
            const f64 to = std::min(static_cast<f64>(end), static_cast<f64>(visibleEnd));
            if (!(to > from)) {
                return;
            }
            const f64 origin = static_cast<f64>(begin);
            const f64 period = static_cast<f64>(dash) + static_cast<f64>(gap);
            const f64 first = std::floor((from - origin) / period);
            const f64 count = std::min(std::ceil((to - origin) / period) - first, MAX_DASHES_PER_EDGE);
            for (u32 index = 0; static_cast<f64>(index) < count; ++index) {
                const f32 start = static_cast<f32>(origin + (first + static_cast<f64>(index)) * period);
                const f32 stop = std::min(start + dash, end);
                if (stop > start) {
                    emit(start, stop);
                }
            }
        }

        /*-------------------------------------------------------------------*/
        // Gradient bands

        /// <summary>
        /// A stretch of a gradient's parameter (0 at the start, 1 at the end) over which the colour runs linearly from
        /// one colour to another; before the first stop and after the last the end colours hold.
        /// </summary>
        struct gradient_band {
            f32 from = 0.0f;
            f32 to = 1.0f;
            theme_colour fromColour = {};
            theme_colour toColour = {};
        };

        // Validated fills have at most MAX_LINEAR_STOPS stops; a hand-made fill with more uses its first ones.
        constexpr usize MAX_BANDS = MAX_LINEAR_STOPS + 1;

        struct gradient_bands {
            std::array<gradient_band, MAX_BANDS> bands = {};
            usize count = 0;

            void add(f32 from, f32 to, const theme_colour &fromColour, const theme_colour &toColour) noexcept {
                if (!(to > from) || count == bands.size()) {
                    return;
                }
                bands[count] = gradient_band{from, to, fromColour, toColour};
                ++count;
            }
        };

        /// <summary>
        /// The bands of a fill's stops: positions clamped to 0 to 1 and made ascending, so a hand-made fill that
        /// breaks the rules still draws something sensible; equal neighbours make a hard edge (no band between).
        /// </summary>
        [[nodiscard]] gradient_bands bands_of(std::span<const theme_gradient_stop> stops) noexcept {
            gradient_bands result = {};
            const usize count = std::min(stops.size(), MAX_LINEAR_STOPS);
            std::array<f32, MAX_LINEAR_STOPS> positions = {};
            f32 previous = 0.0f;
            for (usize index = 0; index < count; ++index) {
                const f32 position = std::isfinite(stops[index].position) ? stops[index].position : 0.0f;
                previous = std::max(previous, std::clamp(position, 0.0f, 1.0f));
                positions[index] = previous;
            }
            result.add(0.0f, positions[0], stops[0].colour, stops[0].colour);
            for (usize index = 0; index + 1 < count; ++index) {
                result.add(positions[index], positions[index + 1], stops[index].colour, stops[index + 1].colour);
            }
            result.add(positions[count - 1], 1.0f, stops[count - 1].colour, stops[count - 1].colour);
            return result;
        }

        [[nodiscard]] ImU32 band_colour(const gradient_band &band, f32 parameter) noexcept {
            const f32 fraction = std::clamp((parameter - band.from) / (band.to - band.from), 0.0f, 1.0f);
            return to_imcolour(mix_theme_colours(band.fromColour, band.toColour, fraction));
        }

        /*-------------------------------------------------------------------*/
        // Linear fills

        // A rectangle cut by two parallel lines has at most six corners; eight leaves room for rounding.
        constexpr usize MAX_POLYGON = 8;

        struct polygon {
            std::array<ImVec2, MAX_POLYGON> points = {};
            usize count = 0;
        };

        /// <summary>
        /// The part of 'input' where the gradient parameter is at least 'limit' (keepAbove) or at most it.
        /// </summary>
        [[nodiscard]] polygon clip_polygon(
          const polygon &input,
          const ImVec2 &start,
          const ImVec2 &direction,
          f32 length,
          f32 limit,
          bool keepAbove
        ) noexcept {
            const auto inside = [&](const ImVec2 &point) noexcept {
                const f32 parameter = ((point.x - start.x) * direction.x + (point.y - start.y) * direction.y) / length;
                return keepAbove ? parameter - limit : limit - parameter;
            };
            polygon output = {};
            for (usize index = 0; index < input.count; ++index) {
                const ImVec2 &current = input.points[index];
                const ImVec2 &next = input.points[(index + 1) % input.count];
                const f32 currentSide = inside(current);
                const f32 nextSide = inside(next);
                if (currentSide >= 0.0f && output.count < MAX_POLYGON) {
                    output.points[output.count] = current;
                    ++output.count;
                }
                if ((currentSide >= 0.0f) != (nextSide >= 0.0f) && output.count < MAX_POLYGON) {
                    const f32 fraction = currentSide / (currentSide - nextSide);
                    output.points[output.count] = ImVec2(
                      current.x + (next.x - current.x) * fraction,
                      current.y + (next.y - current.y) * fraction
                    );
                    ++output.count;
                }
            }
            return output;
        }

        void fill_linear(ImDrawList &drawList, const ImVec2 &min, const ImVec2 &max, const theme_fill &fill) {
            const f32 radians = (std::isfinite(fill.angle) ? fill.angle : 180.0f) * std::numbers::pi_v<f32> / 180.0f;
            const ImVec2 direction(std::sin(radians), -std::cos(radians));
            const f32 width = max.x - min.x;
            const f32 height = max.y - min.y;
            // CSS: the gradient line is as long as the rectangle's extent along it, so the corners it meets first and
            // last take exactly the first and the last stop.
            const f32 length = std::abs(width * direction.x) + std::abs(height * direction.y);
            const ImVec2 centre((min.x + max.x) * 0.5f, (min.y + max.y) * 0.5f);
            const ImVec2 start(centre.x - direction.x * length * 0.5f, centre.y - direction.y * length * 0.5f);
            const auto parameter_of = [&](const ImVec2 &point) noexcept {
                return ((point.x - start.x) * direction.x + (point.y - start.y) * direction.y) / length;
            };

            polygon rectangle = {};
            rectangle.points = {min, ImVec2(max.x, min.y), max, ImVec2(min.x, max.y)};
            rectangle.count = 4;
            const gradient_bands bands = bands_of(fill.stops);
            std::array<polygon, MAX_BANDS> pieces = {};
            int vertexCount = 0;
            int indexCount = 0;
            for (usize index = 0; index < bands.count; ++index) {
                const gradient_band &band = bands.bands[index];
                // The outer bands reach past the rectangle's ends, so rounding never leaves a seam at a corner.
                const f32 from = index == 0 ? -1.0f : band.from;
                const f32 to = index + 1 == bands.count ? 2.0f : band.to;
                const polygon above = clip_polygon(rectangle, start, direction, length, from, true);
                pieces[index] = clip_polygon(above, start, direction, length, to, false);
                if (pieces[index].count >= 3) {
                    vertexCount += static_cast<int>(pieces[index].count);
                    indexCount += static_cast<int>(pieces[index].count - 2) * 3;
                }
            }
            if (vertexCount == 0) {
                return;
            }
            // One reservation: the indices below are relative to one base vertex.
            drawList.PrimReserve(indexCount, vertexCount);
            const ImVec2 uv = drawList._Data->TexUvWhitePixel;
            u32 base = drawList._VtxCurrentIdx;
            for (usize index = 0; index < bands.count; ++index) {
                const polygon &piece = pieces[index];
                if (piece.count < 3) {
                    continue;
                }
                for (usize corner = 2; corner < piece.count; ++corner) {
                    drawList.PrimWriteIdx(static_cast<ImDrawIdx>(base));
                    drawList.PrimWriteIdx(static_cast<ImDrawIdx>(base + corner - 1));
                    drawList.PrimWriteIdx(static_cast<ImDrawIdx>(base + corner));
                }
                for (usize corner = 0; corner < piece.count; ++corner) {
                    const ImVec2 &point = piece.points[corner];
                    drawList.PrimWriteVtx(point, uv, band_colour(bands.bands[index], parameter_of(point)));
                }
                base += static_cast<u32>(piece.count);
            }
        }

        /*-------------------------------------------------------------------*/
        // Radial fills

        void write_ring(
          ImDrawList &drawList,
          const ImVec2 &centre,
          const ImVec2 &radii,
          f32 parameter,
          ImU32 colour,
          const ImVec2 &uv
        ) {
            for (u32 segment = 0; segment < RADIAL_FILL_SEGMENTS; ++segment) {
                const f32 angle = 2.0f * std::numbers::pi_v<f32> * static_cast<f32>(segment) /
                  static_cast<f32>(RADIAL_FILL_SEGMENTS);
                const ImVec2 point(
                  centre.x + std::cos(angle) * radii.x * parameter,
                  centre.y + std::sin(angle) * radii.y * parameter
                );
                drawList.PrimWriteVtx(point, uv, colour);
            }
        }

        void fill_radial(ImDrawList &drawList, const ImVec2 &min, const ImVec2 &max, const theme_fill &fill) {
            const f32 centreX = std::isfinite(fill.centre.x) ? std::clamp(fill.centre.x, 0.0f, 1.0f) : 0.5f;
            const f32 centreY = std::isfinite(fill.centre.y) ? std::clamp(fill.centre.y, 0.0f, 1.0f) : 0.5f;
            const ImVec2 centre(min.x + (max.x - min.x) * centreX, min.y + (max.y - min.y) * centreY);
            // CSS's farthest-corner ellipse: the shape of the farthest sides, scaled to pass through that corner.
            const f32 farthestX = std::max(centre.x - min.x, max.x - centre.x);
            const f32 farthestY = std::max(centre.y - min.y, max.y - centre.y);
            const ImVec2 radii(farthestX * std::numbers::sqrt2_v<f32>, farthestY * std::numbers::sqrt2_v<f32>);
            const gradient_bands bands = bands_of(fill.stops);
            if (bands.count == 0) {
                return;
            }

            // Count first: a ring shared by two bands (the same colour on both sides) is written once.
            const int segments = static_cast<int>(RADIAL_FILL_SEGMENTS);
            int vertexCount = 0;
            int indexCount = 0;
            for (usize index = 0; index < bands.count; ++index) {
                const gradient_band &band = bands.bands[index];
                const bool shared = index > 0 && bands.bands[index - 1].toColour == band.fromColour;
                if (band.from <= 0.0f) {
                    vertexCount += 1 + segments;
                    indexCount += segments * 3;
                    continue;
                }
                vertexCount += (shared ? 0 : segments) + segments;
                indexCount += segments * 6;
            }

            drawList.PushClipRect(min, max, true);
            drawList.PrimReserve(indexCount, vertexCount);
            const ImVec2 uv = drawList._Data->TexUvWhitePixel;
            u32 next = drawList._VtxCurrentIdx;
            u32 outerRing = 0;
            for (usize index = 0; index < bands.count; ++index) {
                const gradient_band &band = bands.bands[index];
                const ImU32 fromColour = to_imcolour(band.fromColour);
                const ImU32 toColour = to_imcolour(band.toColour);
                const u32 count = RADIAL_FILL_SEGMENTS;
                if (band.from <= 0.0f) {
                    const u32 centreIndex = next;
                    drawList.PrimWriteVtx(centre, uv, fromColour);
                    write_ring(drawList, centre, radii, band.to, toColour, uv);
                    outerRing = centreIndex + 1;
                    next += 1 + count;
                    for (u32 segment = 0; segment < count; ++segment) {
                        drawList.PrimWriteIdx(static_cast<ImDrawIdx>(centreIndex));
                        drawList.PrimWriteIdx(static_cast<ImDrawIdx>(outerRing + segment));
                        drawList.PrimWriteIdx(static_cast<ImDrawIdx>(outerRing + (segment + 1) % count));
                    }
                    continue;
                }
                u32 innerRing = outerRing;
                const bool shared = index > 0 && bands.bands[index - 1].toColour == band.fromColour;
                if (!shared) {
                    innerRing = next;
                    write_ring(drawList, centre, radii, band.from, fromColour, uv);
                    next += count;
                }
                outerRing = next;
                write_ring(drawList, centre, radii, band.to, toColour, uv);
                next += count;
                for (u32 segment = 0; segment < count; ++segment) {
                    const u32 following = (segment + 1) % count;
                    drawList.PrimWriteIdx(static_cast<ImDrawIdx>(innerRing + segment));
                    drawList.PrimWriteIdx(static_cast<ImDrawIdx>(outerRing + segment));
                    drawList.PrimWriteIdx(static_cast<ImDrawIdx>(outerRing + following));
                    drawList.PrimWriteIdx(static_cast<ImDrawIdx>(innerRing + segment));
                    drawList.PrimWriteIdx(static_cast<ImDrawIdx>(outerRing + following));
                    drawList.PrimWriteIdx(static_cast<ImDrawIdx>(innerRing + following));
                }
            }
            drawList.PopClipRect();
        }
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Text metrics

    text_metrics::~text_metrics() = default;

    fixed_text_metrics::fixed_text_metrics(f32 emAdvance, f32 scale) noexcept :
        mEmAdvance(positive_or(emAdvance, 0.6f)),
        mScale(positive_or(scale, 1.0f)) {}

    fixed_text_metrics::~fixed_text_metrics() = default;

    math::vec2 fixed_text_metrics::measure(type_role role, std::string_view text) const {
        const type_spec spec = spec_of(role);
        const f32 lineHeight = spec.lineHeight > 0.0f ? spec.lineHeight : std::round(spec.size * 1.25f);
        const f32 width = static_cast<f32>(count_code_points(text)) * spec.size * mEmAdvance;
        return math::vec2(width * mScale, lineHeight * mScale);
    }

    bool cuts_text(f32 textWidth, f32 width) noexcept {
        return !(width > 0.0f) || textWidth > width + TEXT_FIT_TOLERANCE;
    }

    usize count_code_points(std::string_view text) noexcept {
        usize count = 0;
        for (const char character : text) {
            // Continuation bytes (10xxxxxx) belong to the code point before them.
            if ((static_cast<unsigned char>(character) & 0xC0u) != 0x80u) {
                ++count;
            }
        }
        return count;
    }

    math::vec2 measure_text(type_role role, std::string_view text) {
        const kit_context *kit = current();
        if (kit == nullptr) {
            return math::vec2(0.0f, 0.0f);
        }
        return kit->metrics().measure(role, text);
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Chrome fills

    u32 paint_theme_fill(ImDrawList &drawList, const rect &area, const theme_fill &fill) {
        if (area.empty()) {
            return 0;
        }
        const int before = drawList.VtxBuffer.Size;
        const ImVec2 topLeft = to_imvec(area.min);
        const ImVec2 bottomRight = to_imvec(area.max);
        if (fill.kind == theme_fill_kind::FLAT || fill.stops.size() < MIN_GRADIENT_STOPS) {
            const bool fromStop = fill.kind != theme_fill_kind::FLAT && fill.stops.size() == 1;
            const theme_colour &colour = fromStop ? fill.stops.front().colour : fill.colour;
            drawList.AddRectFilled(topLeft, bottomRight, to_imcolour(colour));
        } else if (fill.kind == theme_fill_kind::LINEAR) {
            fill_linear(drawList, topLeft, bottomRight, fill);
        } else {
            fill_radial(drawList, topLeft, bottomRight, fill);
        }
        return static_cast<u32>(drawList.VtxBuffer.Size - before);
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // painter

    painter::painter() noexcept = default;

    painter::painter(ImDrawList &drawList, kit_context &kit, u32 recordItem) noexcept :
        mDrawList(&drawList),
        mKit(&kit),
        mRecordItem(recordItem) {}

    painter painter::window(u32 recordItem) {
        kit_context *kit = current();
        CONJURE_ASSERT(kit != nullptr, "painter::window needs a current kit_context");
        const ImGuiWindow *window = ImGui::GetCurrentContext() != nullptr ? ImGui::GetCurrentWindowRead() : nullptr;
        CONJURE_ASSERT(window != nullptr, "painter::window needs an ImGui window");
        if (kit == nullptr || window == nullptr) {
            return painter();
        }
        // The window's own draw list, read without GetWindowDrawList: that marks the window written, and painting
        // right after Begin() would then make IsItemHovered() say no for the title bar or tab Begin() submitted.
        return painter(*window->DrawList, *kit, recordItem);
    }

    const token_set &painter::tokens() const noexcept {
        static const token_set EMPTY = {};
        return mKit != nullptr ? mKit->tokens() : EMPTY;
    }

    u32 painter::packed(colour_token colour) const noexcept {
        return to_imcolour(tokens().colour(colour));
    }

    void painter::fill(const rect &area, colour_token colour, f32 radius, corner_flags corners) const {
        fill_colour(area, tokens().colour(colour), radius, corners);
    }

    void painter::fill_colour(const rect &area, const theme_colour &colour, f32 radius, corner_flags corners) const {
        if (!usable()) {
            return;
        }
        const rect snapped = snap(area);
        if (snapped.empty() || colour.a == 0) {
            return;
        }
        mDrawList->AddRectFilled(
          to_imvec(snapped.min),
          to_imvec(snapped.max),
          to_imcolour(colour),
          std::max(0.0f, radius),
          corner_draw_flags(corners)
        );
    }

    void painter::fill_gradient(
      const rect &area,
      const theme_colour &topLeft,
      const theme_colour &topRight,
      const theme_colour &bottomRight,
      const theme_colour &bottomLeft
    ) const {
        if (!usable()) {
            return;
        }
        const rect snapped = snap(area);
        if (snapped.empty()) {
            return;
        }
        if (topLeft.a == 0 && topRight.a == 0 && bottomRight.a == 0 && bottomLeft.a == 0) {
            return;
        }
        mDrawList->AddRectFilledMultiColor(
          to_imvec(snapped.min),
          to_imvec(snapped.max),
          to_imcolour(topLeft),
          to_imcolour(topRight),
          to_imcolour(bottomRight),
          to_imcolour(bottomLeft)
        );
    }

    u32 painter::fill(const rect &area, fill_token chrome) const {
        if (!usable()) {
            return 0;
        }
        return paint_theme_fill(*mDrawList, snap(area), tokens().fill(chrome));
    }

    void painter::stroke(const rect &area, colour_token colour, f32 radius, f32 thickness, corner_flags corners) const {
        if (!usable()) {
            return;
        }
        const rect snapped = snap(area);
        const theme_colour &value = tokens().colour(colour);
        if (snapped.empty() || value.a == 0) {
            return;
        }
        const f32 width = positive_or(thickness, tokens().px(metric::LINE_WIDTH));
        // The centre line lies half the width inside the edge, so the stroke covers exactly 'width' pixels there: a
        // 1 px stroke is AddRect of the snapped rectangle itself.
        const f32 centre = width * 0.5f;
        const f32 inset = centre - ADD_RECT_INSET;
        mDrawList->AddRect(
          ImVec2(snapped.min.x + inset, snapped.min.y + inset),
          ImVec2(snapped.max.x - inset, snapped.max.y - inset),
          to_imcolour(value),
          std::max(0.0f, radius - centre),
          corner_draw_flags(corners),
          width
        );
    }

    void painter::dashed(
      const rect &area,
      colour_token colour,
      f32 dash,
      f32 gap,
      f32 thickness,
      f32 radius
    ) const {
        if (!usable()) {
            return;
        }
        const rect snapped = snap(area);
        if (snapped.empty() || !(dash > 0.0f)) {
            return;
        }
        const f32 width = positive_or(thickness, tokens().px(metric::LINE_WIDTH));
        // A dash is at least a pixel and neither a dash nor a gap is longer than the rectangle (one dash then covers an
        // edge), so an edge never has more dashes than pixels, whatever the numbers given.
        const f32 longest = std::max(snapped.width(), snapped.height());
        const f32 dashLength = std::min(std::max(dash, 1.0f), longest);
        const f32 gapLength = gap > 0.0f ? std::min(gap, longest) : 0.0f;
        const ImU32 packedColour = packed(colour);
        // A corner arc may take at most half of either side, as ImGui's rounded rectangles do.
        const f32 limit = std::min(snapped.width(), snapped.height()) * 0.5f;
        const f32 corner = std::isfinite(radius) ? std::clamp(radius, 0.0f, limit) : 0.0f;
        // Each edge as filled dashes inside the rectangle between the corners; the pattern restarts at every corner.
        // Only the dashes inside the clip rectangle are written: an outline longer than the window costs what shows.
        // That is the rectangle the draw commands take, the command header's, which a draw list has even with no clip
        // rectangle pushed (GetClipRectMin reads the stack, which is empty then).
        const ImVec4 &clip = mDrawList->_CmdHeader.ClipRect;
        const ImVec2 clipMin(clip.x, clip.y);
        const ImVec2 clipMax(clip.z, clip.w);
        const auto horizontal = [&](f32 y) {
            for_each_dash(
              snapped.min.x + corner,
              snapped.max.x - corner,
              dashLength,
              gapLength,
              clipMin.x,
              clipMax.x,
              [&](f32 start, f32 stop) {
                  mDrawList->AddRectFilled(ImVec2(start, y), ImVec2(stop, y + width), packedColour);
              }
            );
        };
        const auto vertical = [&](f32 x) {
            for_each_dash(
              snapped.min.y + corner,
              snapped.max.y - corner,
              dashLength,
              gapLength,
              clipMin.y,
              clipMax.y,
              [&](f32 start, f32 stop) {
                  mDrawList->AddRectFilled(ImVec2(x, start), ImVec2(x + width, stop), packedColour);
              }
            );
        };
        horizontal(snapped.min.y);
        horizontal(snapped.max.y - width);
        vertical(snapped.min.x);
        vertical(snapped.max.x - width);
        if (corner <= 0.0f) {
            return;
        }
        // The arcs on the stroke's centre line, so they meet the dashes' inner and outer edges.
        const f32 half = width * 0.5f;
        const f32 arcRadius = std::max(0.0f, corner - half);
        constexpr f32 PI = std::numbers::pi_v<f32>;
        const std::array<std::pair<ImVec2, f32>, 4> corners = {{
            {ImVec2(snapped.min.x + corner, snapped.min.y + corner), PI},
            {ImVec2(snapped.max.x - corner, snapped.min.y + corner), PI * 1.5f},
            {ImVec2(snapped.max.x - corner, snapped.max.y - corner), 0.0f},
            {ImVec2(snapped.min.x + corner, snapped.max.y - corner), PI * 0.5f},
        }};
        for (const auto &[centre, start] : corners) {
            mDrawList->PathArcTo(centre, arcRadius, start, start + PI * 0.5f);
            mDrawList->PathStroke(packedColour, ImDrawFlags_None, width);
        }
    }

    void painter::ring(
      const rect &area,
      colour_token colour,
      f32 radius,
      f32 thickness,
      f32 offset,
      corner_flags corners
    ) const {
        if (!usable()) {
            return;
        }
        const rect snapped = snap(area);
        if (snapped.empty()) {
            return;
        }
        const f32 width = positive_or(thickness, tokens().px(metric::LINE_WIDTH));
        // The centre line lies 'offset' and half the width outside the edge, so the ring covers exactly 'width' pixels
        // from 'offset' pixels out: a 1 px ring at offset 0 is the pixels around the rectangle, never its edge.
        const f32 centre = std::max(0.0f, offset) + width * 0.5f;
        const f32 grow = centre + ADD_RECT_INSET;
        mDrawList->AddRect(
          ImVec2(snapped.min.x - grow, snapped.min.y - grow),
          ImVec2(snapped.max.x + grow, snapped.max.y + grow),
          packed(colour),
          radius > 0.0f ? radius + centre : 0.0f,
          corner_draw_flags(corners),
          width
        );
    }

    void painter::line(const math::vec2 &from, const math::vec2 &to, colour_token colour, f32 thickness) const {
        if (!usable()) {
            return;
        }
        const f32 width = positive_or(thickness, tokens().px(metric::LINE_WIDTH));
        if (from.y == to.y) {
            const f32 top = std::round(from.y - width * 0.5f);
            const f32 left = std::min(from.x, to.x);
            const f32 right = std::max(from.x, to.x);
            fill(rect{math::vec2(left, top), math::vec2(right, top + width)}, colour);
            return;
        }
        if (from.x == to.x) {
            const f32 left = std::round(from.x - width * 0.5f);
            const f32 top = std::min(from.y, to.y);
            const f32 bottom = std::max(from.y, to.y);
            fill(rect{math::vec2(left, top), math::vec2(left + width, bottom)}, colour);
            return;
        }
        mDrawList->AddLine(to_imvec(from), to_imvec(to), packed(colour), width);
    }

    void painter::dashed_line(
      const math::vec2 &from,
      const math::vec2 &to,
      colour_token colour,
      f32 dash,
      f32 gap,
      f32 thickness,
      f32 phase
    ) const {
        if (!usable() || !(dash > 0.0f)) {
            return;
        }
        // Where the pattern starts, before 'from': a line that runs on from another keeps its dashes and gaps whole.
        const bool runsOn = std::isfinite(phase) && phase > 0.0f;
        const f32 period = std::max(dash, 1.0f) + std::max(gap, 0.0f);
        const f32 begin = runsOn ? -std::fmod(phase, period) : 0.0f;
        const bool finite = std::isfinite(from.x) && std::isfinite(from.y) && std::isfinite(to.x) &&
          std::isfinite(to.y);
        if (!finite) {
            return;
        }
        const f32 width = positive_or(thickness, tokens().px(metric::LINE_WIDTH));
        const ImU32 packedColour = packed(colour);
        const ImVec4 &clip = mDrawList->_CmdHeader.ClipRect;
        // An edge along an axis is filled as rectangles on whole pixels, as line() fills it: its ends are snapped along
        // the axis and its dashes and gaps are whole pixels (metric values), so every dash edge is crisp.
        if (from.y == to.y || from.x == to.x) {
            const bool horizontal = from.y == to.y;
            const f32 start = std::round(horizontal ? from.x : from.y);
            const f32 end = std::round(horizontal ? to.x : to.y);
            const f32 length = std::abs(end - start);
            if (!(length > 0.0f)) {
                return;
            }
            const f32 dashLength = runsOn ? std::max(dash, 1.0f) : std::min(std::max(dash, 1.0f), length);
            const f32 gapLength = gap > 0.0f ? (runsOn ? gap : std::min(gap, length)) : 0.0f;
            const f32 direction = end >= start ? 1.0f : -1.0f;
            const f32 across = std::round((horizontal ? from.y : from.x) - width * 0.5f);
            // The clip rectangle along the line, as distances from its start.
            const f32 clipLow = horizontal ? clip.x : clip.y;
            const f32 clipHigh = horizontal ? clip.z : clip.w;
            const f32 visibleBegin = direction > 0.0f ? clipLow - start : start - clipHigh;
            const f32 visibleEnd = direction > 0.0f ? clipHigh - start : start - clipLow;
            const auto emit = [&](f32 patternStart, f32 dashStop) {
                // A dash the pattern started before the line's start begins at it.
                const f32 dashStart = std::max(patternStart, 0.0f);
                if (!(dashStop > dashStart)) {
                    return;
                }
                const f32 low = std::min(start + direction * dashStart, start + direction * dashStop);
                const f32 high = std::max(start + direction * dashStart, start + direction * dashStop);
                if (horizontal) {
                    mDrawList->AddRectFilled(ImVec2(low, across), ImVec2(high, across + width), packedColour);
                } else {
                    mDrawList->AddRectFilled(ImVec2(across, low), ImVec2(across + width, high), packedColour);
                }
            };
            for_each_dash(begin, length, dashLength, gapLength, std::max(visibleBegin, 0.0f), visibleEnd, emit);
            return;
        }

        const math::vec2 delta = to - from;
        const f32 length = std::sqrt(delta.x * delta.x + delta.y * delta.y);
        if (!(length > 0.0f) || !std::isfinite(length)) {
            return;
        }
        const math::vec2 unit = delta / length;
        const f32 dashLength = runsOn ? std::max(dash, 1.0f) : std::min(std::max(dash, 1.0f), length);
        const f32 gapLength = gap > 0.0f ? (runsOn ? gap : std::min(gap, length)) : 0.0f;
        // The stretch of the line inside the clip rectangle grown by the stroke's width (Liang and Barsky's clip), as
        // distances from its start: the dashes outside it are never written.
        f32 visibleBegin = 0.0f;
        f32 visibleEnd = length;
        const f32 grow = width;
        const std::array<std::pair<f32, f32>, 4> bounds = {{
            {-unit.x, from.x - (clip.x - grow)},
            {unit.x, (clip.z + grow) - from.x},
            {-unit.y, from.y - (clip.y - grow)},
            {unit.y, (clip.w + grow) - from.y},
        }};
        for (const auto &[towards, room] : bounds) {
            if (towards == 0.0f) {
                if (room < 0.0f) {
                    return;
                }
                continue;
            }
            const f32 reach = room / towards;
            if (towards < 0.0f) {
                visibleBegin = std::max(visibleBegin, reach);
            } else {
                visibleEnd = std::min(visibleEnd, reach);
            }
        }
        if (!(visibleEnd > visibleBegin)) {
            return;
        }
        const auto stroke = [&](f32 patternStart, f32 dashStop) {
            // A dash the pattern started before the line's start begins at it.
            const f32 dashStart = std::max(patternStart, 0.0f);
            if (!(dashStop > dashStart)) {
                return;
            }
            const math::vec2 start = from + unit * dashStart;
            const math::vec2 stop = from + unit * dashStop;
            mDrawList->AddLine(to_imvec(start), to_imvec(stop), packedColour, width);
        };
        for_each_dash(begin, length, dashLength, gapLength, visibleBegin, visibleEnd, stroke);
    }

    void painter::polyline(std::span<const math::vec2> points, colour_token colour, f32 thickness) const {
        if (!usable() || points.size() < 2) {
            return;
        }
        const theme_colour &value = tokens().colour(colour);
        if (value.a == 0) {
            return;
        }
        for (const math::vec2 &point : points) {
            if (!std::isfinite(point.x) || !std::isfinite(point.y)) {
                return;
            }
        }
        // Segment by segment: ImGui's joined stroke mitres a sharp turn up to ten times the width past its point, so a
        // sparkline's spike would show higher than its value.
        const f32 width = positive_or(thickness, tokens().px(metric::LINE_WIDTH));
        const ImU32 packedColour = to_imcolour(value);
        for (usize index = 1; index < points.size(); ++index) {
            mDrawList->AddLine(to_imvec(points[index - 1]), to_imvec(points[index]), packedColour, width);
        }
    }

    void painter::polygon(
      std::span<const math::vec2> points,
      colour_token fill,
      colour_token edge,
      f32 thickness
    ) const {
        if (usable()) {
            polygon(points, tokens().colour(fill), tokens().colour(edge), thickness);
        }
    }

    void painter::polygon(
      std::span<const math::vec2> points,
      const theme_colour &inside,
      const theme_colour &outline,
      f32 thickness
    ) const {
        constexpr usize MAX_POINTS = 16;
        if (!usable() || points.size() < 3 || points.size() > MAX_POINTS) {
            return;
        }
        std::array<ImVec2, MAX_POINTS> corners = {};
        for (usize index = 0; index < points.size(); ++index) {
            if (!std::isfinite(points[index].x) || !std::isfinite(points[index].y)) {
                return;
            }
            corners[index] = to_imvec(points[index]);
        }
        const int count = static_cast<int>(points.size());
        if (inside.a != 0) {
            mDrawList->AddConvexPolyFilled(corners.data(), count, to_imcolour(inside));
        }
        if (outline.a != 0) {
            const f32 width = positive_or(thickness, tokens().px(metric::LINE_WIDTH));
            mDrawList->AddPolyline(corners.data(), count, to_imcolour(outline), ImDrawFlags_Closed, width);
        }
    }

    void painter::dot(const math::vec2 &centre, f32 diameter, colour_token colour) const {
        if (usable()) {
            dot(centre, diameter, tokens().colour(colour));
        }
    }

    void painter::dot(const math::vec2 &centre, f32 diameter, const theme_colour &colour) const {
        if (!usable() || !(diameter > 0.0f)) {
            return;
        }
        const f32 radius = diameter * 0.5f;
        const ImVec2 corner(std::round(centre.x - radius), std::round(centre.y - radius));
        mDrawList->AddCircleFilled(ImVec2(corner.x + radius, corner.y + radius), radius, to_imcolour(colour));
    }

    void painter::circle(const math::vec2 &centre, f32 diameter, colour_token colour, f32 thickness) const {
        if (!usable()) {
            return;
        }
        const f32 width = positive_or(thickness, tokens().px(metric::LINE_WIDTH));
        if (!std::isfinite(diameter) || !(diameter > width) || !std::isfinite(centre.x) || !std::isfinite(centre.y)) {
            return;
        }
        // The disc dot() fills for this centre and diameter, its outline's centre line half the width inside its edge.
        const f32 radius = diameter * 0.5f;
        const ImVec2 corner(std::round(centre.x - radius), std::round(centre.y - radius));
        const ImVec2 disc(corner.x + radius, corner.y + radius);
        mDrawList->AddCircle(disc, radius - width * 0.5f, packed(colour), 0, width);
    }

    void painter::icon(std::string_view name, const math::vec2 &position, f32 pixelSize, colour_token colour) const {
        if (!usable()) {
            return;
        }
        // The disabled look is one content colour for every widget (3.16.4, DISABLED_TEXT, which the kit's widgets
        // pass here): a token or literal paint, such as snap.grid's accent, would keep the control looking live.
        const icon_tint tint = is_disabled() ? icon_tint::CALLER : icon_tint::OWN;
        (void) mKit->icons().draw(*mDrawList, name, position, pixelSize, tokens().colour(colour), tokens(), tint);
    }

    void painter::icon(
      std::string_view name,
      const math::vec2 &position,
      f32 pixelSize,
      colour_token colour,
      icon_turn turn
    ) const {
        if (!usable()) {
            return;
        }
        const int first = mDrawList->VtxBuffer.Size;
        icon(name, position, pixelSize, colour);
        if (turn == icon_turn::NONE) {
            return;
        }
        // The icon's own vertices turned about its square's centre (where icon() rounded the corner to): a quarter
        // turn makes down right, a half turn up. A cached mesh is copied, so the turn changes nothing but this draw.
        const f32 half = pixelSize * 0.5f;
        const f32 centreX = std::round(position.x) + half;
        const f32 centreY = std::round(position.y) + half;
        const bool quarter = turn == icon_turn::QUARTER;
        for (int index = first; index < mDrawList->VtxBuffer.Size; ++index) {
            ImDrawVert &vertex = mDrawList->VtxBuffer[index];
            const f32 x = vertex.pos.x - centreX;
            const f32 y = vertex.pos.y - centreY;
            vertex.pos = quarter ? ImVec2(centreX + y, centreY - x) : ImVec2(centreX - x, centreY - y);
        }
    }

    void painter::image(
      u64 texture,
      const rect &area,
      const math::vec2 &uvMin,
      const math::vec2 &uvMax,
      f32 radius
    ) const {
        if (!usable() || texture == 0) {
            return;
        }
        const rect snapped = snap(area);
        if (snapped.empty()) {
            return;
        }
        // Without a radius ImGui draws it as AddImage does.
        mDrawList->AddImageRounded(
          static_cast<ImTextureID>(texture),
          to_imvec(snapped.min),
          to_imvec(snapped.max),
          to_imvec(uvMin),
          to_imvec(uvMax),
          IM_COL32_WHITE,
          std::max(0.0f, radius)
        );
    }

    math::vec2 painter::text(
      type_role role,
      const math::vec2 &position,
      colour_token colour,
      std::string_view text
    ) const {
        if (!usable()) {
            return math::vec2(0.0f, 0.0f);
        }
        const math::vec2 origin(std::round(position.x), std::round(position.y));
        mKit->type().draw(mDrawList, role, origin, packed(colour), text);
        record_text(text, true);
        return mKit->metrics().measure(role, text);
    }

    void painter::text_in(
      type_role role,
      const rect &area,
      colour_token colour,
      std::string_view text,
      text_align align,
      text_cut cut
    ) const {
        if (!usable()) {
            return;
        }
        const math::vec2 size = mKit->metrics().measure(role, text);
        const f32 width = area.width();
        f32 x = area.min.x;
        if (size.x < width && align == text_align::CENTRE) {
            x = area.min.x + (width - size.x) * 0.5f;
        } else if (size.x < width && align == text_align::RIGHT) {
            x = area.max.x - size.x;
        }
        // A text never leaves its rectangle: wider than it, it is cut to the width with an ellipsis, and a rectangle
        // without width (a field narrower than its padding) holds none of it. There the smallest positive width makes
        // the typography draw nothing, ellipsis included, while it still logs the whole text, as for a cut one. A
        // rectangle measured for the text fits it whatever the rounding of its edges (TEXT_FIT_TOLERANCE).
        f32 clipWidth = 0.0f;
        if (!(width > 0.0f)) {
            clipWidth = std::numeric_limits<f32>::min();
        } else if (cuts_text(size.x, width)) {
            clipWidth = width;
        }
        const math::vec2 origin(std::round(x), centre_in(area.min.y, area.height(), size.y));
        mKit->type().draw(mDrawList, role, origin, packed(colour), text, clipWidth, cut);
        record_text(text, clipWidth == 0.0f);
    }

    void painter::shadow(const rect &area, f32 radius, f32 size) const {
        if (!usable()) {
            return;
        }
        // SHADOW_LAYERS widening rounded rectangles of SHADE, each at a SHADOW_LAYERS-th of its opacity, so where they
        // all overlap, at the edge, the shadow is nearly the shade itself. SHADE is black, so the shadow darkens what
        // it covers and lightens nothing: High contrast's black stays black, which a line2 shadow greyed (3.16.12).
        const rect snapped = snap(area);
        theme_colour colour = tokens().colour(colour_token::SHADE);
        colour.a = static_cast<u8>(std::lround(static_cast<f32>(colour.a) / static_cast<f32>(SHADOW_LAYERS)));
        if (snapped.empty() || !(size > 0.0f) || colour.a == 0) {
            return;
        }
        for (i32 layer = SHADOW_LAYERS; layer >= 1; --layer) {
            const f32 grow = size * static_cast<f32>(layer) / static_cast<f32>(SHADOW_LAYERS);
            mDrawList->AddRectFilled(
              ImVec2(snapped.min.x - grow, snapped.min.y - grow + size * 0.5f),
              ImVec2(snapped.max.x + grow, snapped.max.y + grow + size * 0.5f),
              to_imcolour(colour),
              radius + grow
            );
        }
    }

    void painter::record_text(std::string_view text, bool whole) const {
        // The source text, never the private glyphs a ligature draws. typography::draw has already handed it to
        // ImGui's log (when logging is on), so it is not logged again here.
        mKit->record().append_text(mRecordItem, text, whole);
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // clip_scope

    clip_scope::clip_scope(const painter &paint, const rect &area) :
        mDrawList(paint.draw_list()) {
        if (mDrawList == nullptr) {
            return;
        }
        const rect snapped = snap(area);
        if (snapped.empty()) {
            // A rectangle without area (or one that is not finite) shows nothing: a clip of no area at the corner of
            // the one in force, which every later command intersects with.
            const ImVec4 &current = mDrawList->_CmdHeader.ClipRect;
            mDrawList->PushClipRect(ImVec2(current.x, current.y), ImVec2(current.x, current.y), true);
            return;
        }
        mDrawList->PushClipRect(to_imvec(snapped.min), to_imvec(snapped.max), true);
    }

    clip_scope::~clip_scope() {
        if (mDrawList != nullptr) {
            mDrawList->PopClipRect();
        }
    }
}
