#include "ui/elements/elements.h"
#include "ui/paint.h"

#include "conjure/text/glyph_atlas.h"
#include "conjure/text/glyph_pool.h"
#include "conjure/text/text_layout.h"

#include <algorithm>
#include <cmath>
#include <optional>
#include <span>
#include <vector>

namespace conjure::ui::detail {

    namespace {

        // Text sizes text::layout accepts, in pixels.
        constexpr f32 LABEL_MIN_SIZE_PX = 1.0f;
        constexpr f32 LABEL_MAX_SIZE_PX = 4096.0f;

        // A label's own width comes back from layout as the difference of two edges, rounded by this much at most, in
        // pixels; its last glyph must not be cut for that.
        constexpr f32 LABEL_WIDTH_SLACK = 1.0f / 64.0f;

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

        // How the glyphs of one family's face draw at the run's size: from the family's baked pages (12.1.7) or the
        // DYNAMIC pool.
        struct label_source {
            const text::font_family *family = nullptr;
            text::font_face_style face = text::font_face_style::REGULAR;
            text::glyph_atlas atlas = {};       // empty for a DYNAMIC family
            text::glyph_atlas_size baked = {};
            bool subpixel = false;
            bool missReported = false;
            glyph_slot slot = {};               // the pages, the material and the effect of its glyphs
        };

        // 'document' is the font whose pages a baked family's glyphs are in.
        label_source label_source_of(
          const text::font_family &family,
          text::font_face_style face,
          assets::asset_id document,
          f32 sizePx
        ) {
            label_source source = {.family = &family, .face = face, .atlas = text::glyph_atlas(family)};
            source.baked = source.atlas.size_at(sizePx);
            if (source.atlas.empty()) {
                source.subpixel = static_cast<u32>(std::lround(sizePx * 4.0f)) < family.subpixel_below_px() * 4;
                return source;
            }
            source.subpixel = source.baked.phases > 1;
            source.slot.pages = {
              .font = document,
              .family = family.identity(),
              .from = glyph_page_ref::source::FONT_PAGE,
              .nearest = source.baked.nearest,
            };
            source.slot.pageSize = source.atlas.page_size();
            if (family.mode() == text::font_render_mode::SDF) {
                source.slot.material = draw_material::SDF_TEXT;
                source.slot.effect.edgeGain = source.baked.edgeGain / source.slot.effect.softness;
            }
            return source;
        }

        // The tofu box (12.1.16): the outline of the glyph's em box at the run's metrics, four SOLID quads covering
        // each corner once. It never needs a pool page.
        void label_draw_tofu(const text_run &run, const glyph_slot &slot, draw_writer &out) {
            const f32 inset = std::round(slot.advance * LABEL_TOFU_INSET);
            const math::rect box = snap_rect({
              .min = {slot.x + inset, slot.baseline - run.ascender},
              .max = {slot.x + slot.advance - inset, slot.baseline - run.descender},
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
            const f32 scale = slot.lookup.scale;
            const math::vec2 origin = {
              slot.x + static_cast<f32>(placement.bearingX) * scale,
              slot.baseline - static_cast<f32>(placement.bearingY) * scale
            };
            const math::vec2 extent =
              math::vec2(static_cast<f32>(placement.width), static_cast<f32>(placement.height)) * scale;
            const f32 pageSize = static_cast<f32>(slot.pageSize);
            const math::rect uv = {
              .min = {static_cast<f32>(placement.x) / pageSize, static_cast<f32>(placement.y) / pageSize},
              .max = {
                static_cast<f32>(placement.x + placement.width) / pageSize,
                static_cast<f32>(placement.y + placement.height) / pageSize
              },
            };
            glyph_page_ref page = slot.pages;
            page.page = placement.page;
            const text_effect *effect = slot.material == draw_material::SDF_TEXT ? &slot.effect : nullptr;
            out.quad({origin, origin + extent}, uv, run.colour, slot.material, {}, page, effect);
        }

        // A baked glyph's answer: its image in the family's pages, nothing for a glyph without ink, and the tofu box
        // for one the bake does not hold.
        text::glyph_lookup label_baked_glyph(
          const text::glyph_atlas &atlas,
          const text::glyph_atlas_size &size,
          u16 glyph,
          u8 phase,
          text::font_face_style face
        ) {
            const std::optional<text::glyph_placement> placement = atlas.find(size, glyph, phase, face);
            if (!placement.has_value()) {
                return {.status = text::glyph_lookup_status::TOFU};
            }
            if (placement->width == 0) {
                return {.status = text::glyph_lookup_status::EMPTY};
            }
            return {
              .status = text::glyph_lookup_status::CACHED,
              .placement = *placement,
              .scale = size.scale,
            };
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

        // A width that follows the text, its own or a FIT parent's, holds it whole unless a maximum cut it; any other
        // width cuts each line at the last glyph that fits, and a box with no width holds no glyph.
        const bool fitsWidth = label.measured[0] && label.content.x <= label.inner.width() + LABEL_WIDTH_SLACK;
        const text::font_family &family = resolve_family(services.fonts, label.font);
        const text::layout_request request = {
          .text = label.text,
          .style = {.family = family, .sizePx = sizePx},
          .unbounded = fitsWidth,
          .wrapWidth = fitsWidth ? 0.0f : label_layout_width(width),
          .wrap = false,
        };
        const core::result<text::laid_out_text> laid = text::layout(*services.layouts, request);
        if (!laid.has_value()) {
            return run;
        }

        const text::line_metrics metrics = family.metrics_at(sizePx);
        run.ascender = metrics.ascender;
        run.descender = metrics.descender;
        run.tofuStroke = std::max(1.0f, std::round(sizePx / 16.0f));
        const math::rect &clip = frame.surface;
        const u16 sizeQuarterPx = static_cast<u16>(std::lround(sizePx * 4.0f));
        label_source source = {};
        for (const text::text_line &line : laid.value().lines) {
            const f32 baseline = std::round(rect.min.y + line.baseline);
            if (baseline - run.ascender > clip.max.y || baseline - run.descender < clip.min.y) {
                continue;
            }
            const std::span<const text::positioned_glyph> laidGlyphs =
              laid.value().glyphs.subspan(line.firstGlyph, line.glyphCount);
            for (usize index = 0; index < laidGlyphs.size(); ++index) {
                const text::positioned_glyph &glyph = laidGlyphs[index];
                const f32 nextPen = index + 1 < laidGlyphs.size() ? laidGlyphs[index + 1].penX : line.width;
                const f32 penX = rect.min.x + glyph.penX;
                const f32 advance = nextPen - glyph.penX;

                // Glyphs past either edge of the clip are never looked up (12.1.8); a bearing may overhang by an em.
                if (penX - sizePx > clip.max.x) {
                    break;
                }
                if (penX + advance + sizePx < clip.min.x) {
                    continue;
                }

                const text::font_family &from = services.layouts->family_at(family, glyph.family);
                if (source.family != &from || source.face != glyph.face) {
                    const assets::asset_id document = glyph.family == 0 ? label.font : from.document();
                    source = label_source_of(from, glyph.face, document, sizePx);
                }
                glyph_slot slot = source.slot;
                slot.baseline = baseline;
                slot.advance = advance;
                u8 phase = 0;
                if (!source.baked.snapsPen) {
                    slot.x = penX;
                } else if (source.subpixel) {
                    slot.x = std::floor(penX);
                    const i32 quarters = static_cast<i32>(std::lround((penX - slot.x) * 4.0f));
                    slot.x += quarters == 4 ? 1.0f : 0.0f;
                    phase = static_cast<u8>(quarters % 4);
                } else {
                    slot.x = std::round(penX);
                }

                // A character no font has draws the same box in every font, whatever its font's own glyph 0 looks like
                // (12.1.16).
                if (glyph.glyph == 0 || from.is_tofu()) {
                    slot.lookup = {.status = text::glyph_lookup_status::TOFU};
                } else if (!source.atlas.empty()) {
                    slot.lookup = label_baked_glyph(source.atlas, source.baked, glyph.glyph, phase, glyph.face);
                } else if (services.pool != nullptr || services.resident != nullptr) {
                    const text::glyph_key key = {
                      .family = from.identity(),
                      .sizeQuarterPx = sizeQuarterPx,
                      .glyph = glyph.glyph,
                      .face = static_cast<u8>(glyph.face),
                      .phase = phase,
                    };
                    slot.lookup = services.pool != nullptr ? services.pool->lookup(from, key)
                      : services.resident->cached(key);
                }
                glyphs.push_back(slot);
                if (source.baked.miss && !source.missReported && services.pool != nullptr) {
                    source.missReported = true;
                    services.pool->report_scale_miss(from, source.baked.bucketQuarterPx, sizePx, glyph.face);
                }
            }
        }
        run.glyphCount = static_cast<u32>(glyphs.size()) - run.firstGlyph;
        return run;
    }

    void prewarm_labels(
      const element_tree &tree,
      std::span<const u8> lookedUp,
      f32 scale,
      const paint_services &services,
      std::vector<text::font_family> &families
    ) {
        if (services.layouts == nullptr || services.pool == nullptr) {
            return;
        }
        const std::span<const element> elements = tree.elements();
        const std::span<const program_node> nodes = tree.program()->nodes;
        for (usize index = 0; index < elements.size(); ++index) {
            const element &label = elements[index];
            const program_node &node = nodes[index];
            const f32 sizePx = label_size_px(node, scale);
            if (label.type != node_type::LABEL || !label_size_drawable(sizePx)) {
                continue;
            }
            const text::font_family &family = resolve_family(services.fonts, label.font);
            if (family.is_tofu()) {
                continue;
            }
            const auto same = [&family](const text::font_family &known) {
                return known.identity() == family.identity();
            };
            if (std::ranges::none_of(families, same)) {
                families.push_back(family);
            }
            if (label.text.empty() || (!lookedUp.empty() && lookedUp[index] != 0)) {
                continue;
            }
            const text::layout_request request = {.text = label.text, .style = {.family = family, .sizePx = sizePx}};
            const core::result<text::laid_out_text> laid = text::layout(*services.layouts, request);
            if (!laid.has_value()) {
                continue;
            }
            for (const text::positioned_glyph &glyph : laid.value().glyphs) {
                if (glyph.glyph == 0) {
                    continue;       // the label draws the tofu box in its place
                }
                const text::font_family &from = services.layouts->family_at(family, glyph.family);
                const text::glyph_key key = {
                  .family = from.identity(),
                  .sizeQuarterPx = static_cast<u16>(std::lround(sizePx * 4.0f)),
                  .glyph = glyph.glyph,
                  .face = static_cast<u8>(glyph.face),
                };
                services.pool->prewarm(from, key);
            }
        }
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
                case text::glyph_lookup_status::EMPTY:
                case text::glyph_lookup_status::REQUESTED:
                    break;
            }
        }
    }
}
