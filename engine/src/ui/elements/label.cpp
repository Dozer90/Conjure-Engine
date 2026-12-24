#include "ui/elements/elements.h"
#include "ui/paint.h"

#include "conjure/text/glyph_pool.h"
#include "conjure/text/text_layout.h"

#include <algorithm>
#include <cmath>
#include <span>
#include <vector>

namespace conjure::ui::detail {

    namespace {

        // Text sizes text::layout accepts, in pixels.
        constexpr f32 LABEL_MIN_SIZE_PX = 1.0f;
        constexpr f32 LABEL_MAX_SIZE_PX = 4096.0f;

        // The tofu box stands in the glyph's advance, inset by this fraction of it on each side, so boxes in a row
        // stay apart.
        constexpr f32 LABEL_TOFU_INSET = 0.1f;

        // The width a label's text is laid out in: its own, not that of its snapped rectangle, which can be almost a
        // pixel narrower and changes as the label moves. In 64ths of a pixel, so that a label that only moves keeps its
        // layout.
        constexpr f32 LABEL_WIDTH_STEPS = 64.0f;

        f32 label_layout_width(f32 width) noexcept {
            return std::max(std::round(width * LABEL_WIDTH_STEPS) / LABEL_WIDTH_STEPS, 0.0f);
        }

        bool label_size_drawable(f32 sizePx) noexcept {
            return sizePx >= LABEL_MIN_SIZE_PX && sizePx <= LABEL_MAX_SIZE_PX;
        }

        // The tofu box (12.1.16): the outline of the glyph's em box at the run's metrics, four SOLID quads covering
        // each corner once. It never needs a pool page.
        void label_draw_tofu(const text_run &run, const glyph_slot &slot, draw_writer &out) {
            const f32 inset = std::round(slot.advance * LABEL_TOFU_INSET);
            const math::rect box = snap_rect({
              .min = {slot.x + inset, run.baseline - run.ascender},
              .max = {slot.x + slot.advance - inset, run.baseline - run.descender},
            });
            const f32 stroke = std::min(run.tofuStroke, std::floor(std::min(box.width(), box.height()) * 0.5f));
            if (stroke <= 0.0f) {
                return;
            }
            out.solid({box.min, {box.max.x, box.min.y + stroke}}, run.colour);
            out.solid({{box.min.x, box.max.y - stroke}, box.max}, run.colour);
            out.solid({{box.min.x, box.min.y + stroke}, {box.min.x + stroke, box.max.y - stroke}}, run.colour);
            out.solid({{box.max.x - stroke, box.min.y + stroke}, {box.max.x, box.max.y - stroke}}, run.colour);
        }

        void label_draw_glyph(const text_run &run, const glyph_slot &slot, draw_writer &out) {
            const text::glyph_placement &placement = slot.lookup.placement;
            const f32 scale = slot.lookup.status == text::glyph_lookup_status::FALLBACK ? slot.lookup.scale : 1.0f;
            const math::vec2 origin = {
              slot.x + static_cast<f32>(placement.bearingX) * scale,
              run.baseline - static_cast<f32>(placement.bearingY) * scale
            };
            const math::vec2 extent =
              math::vec2(static_cast<f32>(placement.width), static_cast<f32>(placement.height)) * scale;
            constexpr f32 PAGE = static_cast<f32>(text::GLYPH_POOL_PAGE_SIZE);
            const math::rect uv = {
              .min = {static_cast<f32>(placement.x) / PAGE, static_cast<f32>(placement.y) / PAGE},
              .max = {
                static_cast<f32>(placement.x + placement.width) / PAGE,
                static_cast<f32>(placement.y + placement.height) / PAGE
              },
            };
            const glyph_page_ref page = {.page = placement.page, .from = glyph_page_ref::source::DYNAMIC_POOL};
            out.quad({origin, origin + extent}, uv, run.colour, draw_material::COVERAGE_TEXT, {}, page);
        }
    }

    f32 label_size_px(const program_node &node, f32 scale) noexcept {
        return node.size * scale;
    }

    math::vec2 measure_label(
      const element &label,
      const program_node &node,
      f32 scale,
      text::layout_cache *layouts,
      const text::font_family &family
    ) {
        const f32 sizePx = label_size_px(node, scale);
        if (layouts == nullptr || !label_size_drawable(sizePx)) {
            return math::vec2(0.0f);
        }
        const text::layout_request request = {.text = label.text, .style = {.family = family, .sizePx = sizePx}};
        const core::result<text::text_metrics> measured = text::measure(*layouts, request);
        return measured.has_value() ? measured.value().size : math::vec2(0.0f);
    }

    text_run look_up_label(
      const element &label,
      const program_node &node,
      const math::rect &rect,
      f32 width,
      const paint_frame &frame,
      const paint_services &services,
      std::vector<glyph_slot> &glyphs
    ) {
        text_run run = {};
        run.firstGlyph = static_cast<u32>(glyphs.size());
        run.colour = pack_display_colour(label.colour);
        const f32 sizePx = label_size_px(node, frame.scale);
        if (label.text.empty() || services.layouts == nullptr || (run.colour >> 24) == 0 ||
            !label_size_drawable(sizePx)) {
            return run;
        }

        // A FIT width is the text's own; any other width cuts the text at the last glyph that fits, and a box with no
        // width holds no glyph (a maxWidthPx of 0 would mean no limit).
        const bool fitsWidth = node.x.placement == axis_placement::mode::POINT &&
          node.x.size == axis_placement::size_mode::FIT;
        const f32 layoutWidth = label_layout_width(width);
        if (!fitsWidth && !(layoutWidth > 0.0f)) {
            return run;
        }
        const text::font_family &family = resolve_family(services.fonts, label.font);
        const text::layout_request request = {
          .text = label.text,
          .style = {.family = family, .sizePx = sizePx},
          .maxWidthPx = fitsWidth ? 0.0f : layoutWidth,
        };
        const core::result<text::laid_out_text> laid = text::layout(*services.layouts, request);
        if (!laid.has_value()) {
            return run;
        }

        const text::line_metrics metrics = family.metrics_at(sizePx);
        run.baseline = std::round(rect.min.y + laid.value().metrics.baseline);
        run.ascender = metrics.ascender;
        run.descender = metrics.descender;
        run.tofuStroke = std::max(1.0f, std::round(sizePx / 16.0f));
        const math::rect &clip = frame.surface;
        if (run.baseline - run.ascender > clip.max.y || run.baseline - run.descender < clip.min.y) {
            return run;
        }

        const u16 sizeQuarterPx = static_cast<u16>(std::lround(sizePx * 4.0f));
        const bool subpixel = static_cast<u32>(sizeQuarterPx) < family.subpixel_below_px() * 4;
        const std::span<const text::positioned_glyph> laidGlyphs = laid.value().glyphs;
        for (usize index = 0; index < laidGlyphs.size(); ++index) {
            const text::positioned_glyph &glyph = laidGlyphs[index];
            const f32 nextPen =
              index + 1 < laidGlyphs.size() ? laidGlyphs[index + 1].penX : laid.value().metrics.size.x;
            const f32 penX = rect.min.x + glyph.penX;
            const f32 advance = nextPen - glyph.penX;

            // Glyphs past either edge of the clip are never looked up (12.1.8); a bearing may overhang by an em.
            if (penX - sizePx > clip.max.x) {
                break;
            }
            if (penX + advance + sizePx < clip.min.x) {
                continue;
            }

            glyph_slot slot = {.advance = advance};
            u8 phase = 0;
            if (subpixel) {
                slot.x = std::floor(penX);
                const i32 quarters = static_cast<i32>(std::lround((penX - slot.x) * 4.0f));
                slot.x += quarters == 4 ? 1.0f : 0.0f;
                phase = static_cast<u8>(quarters % 4);
            } else {
                slot.x = std::round(penX);
            }

            if (glyph.glyph == 0 || family.is_tofu()) {
                slot.lookup = {.status = text::glyph_lookup_status::TOFU};
            } else if (services.pool != nullptr) {
                const text::glyph_key key = {
                  .family = family.identity(),
                  .sizeQuarterPx = sizeQuarterPx,
                  .glyph = glyph.glyph,
                  .phase = phase,
                };
                slot.lookup = services.pool->lookup(family, key);
            }
            glyphs.push_back(slot);
        }
        run.glyphCount = static_cast<u32>(glyphs.size()) - run.firstGlyph;
        return run;
    }

    void draw_label(const text_run &run, std::span<const glyph_slot> glyphs, draw_writer &out) {
        for (const glyph_slot &slot : glyphs.subspan(run.firstGlyph, run.glyphCount)) {
            switch (slot.lookup.status) {
                case text::glyph_lookup_status::CACHED:
                case text::glyph_lookup_status::FALLBACK:
                    label_draw_glyph(run, slot, out);
                    break;
                case text::glyph_lookup_status::TOFU:
                    label_draw_tofu(run, slot, out);
                    break;
                case text::glyph_lookup_status::REQUESTED:
                case text::glyph_lookup_status::EMPTY:
                    break;
            }
        }
    }
}
